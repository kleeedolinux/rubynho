#include "str.h"
#include "numeric/num.h"

static bool frozen_error(rn_State *L) {
    const char *message = "can't modify frozen String";
    String *name = rn_string(L, "FrozenError", 11);
    if (!name) return false;
    Value klass = rn_table_get(L->constants, name);
    if (klass.type == RN_CLASS) {
        Instance *obj = rn_alloc_obj(L, RN_OBJECT, sizeof(*obj));
        if (!obj) return false;
        obj->klass = klass.as.klass;
        String *key = rn_string(L, "@message", 8);
        Value text = rn_str(L, message, strlen(message));
        if (!key || text.type != RN_STRING) return false;
        L->pending_exception = rn_obj(RN_OBJECT, obj);
        if (!rn_set_ivar(L, L->pending_exception, key, text)) return false;
    }
    return rn_fail(L, RN_RUNTIME, "%s", message);
}

static bool writable(rn_State *L, const String *s) {
    if (s->frozen) return frozen_error(L);
    if (s->locks) return rn_fail(L, RN_RUNTIME, "string modified during iteration");
    return true;
}

/* The stable object is shared by aliases. Its private storage is traced by
 * the collector and is never exposed as a guest String. */
static void adopt(rn_State *L, String *s, String *data) {
    rn_gc_preserve(L, rn_obj(RN_STRING, s->storage));
    s->storage = data;
    s->data = data->data;
    s->len = data->len;
    s->hash = data->hash;
    s->chars = data->chars;
}

/* Integer modulo 256, including promoted negative integers. */
static unsigned char low_byte(Value v) {
    if (v.type == RN_INTEGER) return (unsigned char)v.as.i;
    uint32_t word = v.as.big->limbs[0];
    return (unsigned char)(v.as.big->neg ? 0u - word : word);
}

static size_t part(Value arg, bool raw, char encoded[4], const char **data) {
    if (arg.type == RN_STRING) {
        *data = arg.as.str->data;
        return arg.as.str->len;
    }
    *data = encoded;
    if (raw && num_is_int(arg)) {
        ((unsigned char *)encoded)[0] = low_byte(arg);
        return 1;
    }
    if (arg.type != RN_INTEGER || arg.as.i < 0 || arg.as.i > 0x10ffff) return 0;
    return rn_u8_encode((uint32_t)arg.as.i, encoded);
}

static bool mutate_append(rn_State *L, String *s, int argc, const Value *argv, bool raw) {
    /* Validate the entire argument list before writing. Repeated aliases
     * of the receiver must all see the original bytes. */
    size_t len = s->len;
    if (!rn_charge(L, (uint64_t)argc)) return false;
    for (int i = 0; i < argc; ++i) {
        char encoded[4];
        const char *bytes;
        size_t n = part(argv[i], raw, encoded, &bytes);
        if (!n && argv[i].type != RN_STRING) {
            if (argv[i].type == RN_INTEGER || argv[i].type == RN_BIGINT)
                return rn_fail(L, RN_RANGE, "invalid Unicode codepoint");
            return rn_fail(L, RN_TYPE, "expected String or Integer");
        }
        if (n > UINT32_MAX - sizeof(String) - 1 - len)
            return rn_fail(L, RN_MEMORY, "string too long");
        len += n;
    }
    if (len == s->len) return true;
    if (!rn_charge(L, len - s->len)) return false;
    String *data = s->storage;
    size_t cap = data ? data->obj.size - sizeof(String) - 1 : 0;
    if (!data || len > cap) {
        if (!rn_charge(L, s->len)) return false;
        size_t desired = cap ? cap : 32;
        if (desired < len && desired <= (UINT32_MAX - sizeof(String) - 1) / 2)
            desired *= 2;
        if (desired < len || desired + sizeof(String) + 1 > L->config.memory_limit - L->stats.memory_used)
            desired = len;
        data = rn_string_new(L, desired);
        if (!data) return false;
        memcpy(data->data, s->data, s->len);
    }
    size_t offset = s->len;
    for (int i = 0; i < argc; ++i) {
        char encoded[4];
        const char *bytes;
        size_t n = part(argv[i], raw, encoded, &bytes);
        memcpy(data->data + offset, bytes, n);
        offset += n;
    }
    data->data[len] = '\0';
    data->len = len;
    data->hash = rn_string_hash_extend(s->hash, data->data + s->len, len - s->len);
    /* A split UTF-8 character can become complete across the boundary. */
    data->chars = 0;
    adopt(L, s, data);
    return true;
}

static bool mutate_transform(RN_METHOD_ARGS) {
    static const char *const methods[] = {
        "upcase!", "downcase!", "swapcase!", "capitalize!", "reverse!",
        "strip!", "lstrip!", "rstrip!", "chomp!", "chop!", "delete_prefix!",
        "delete_suffix!", "delete!", "squeeze!", "tr!", "tr_s!", "sub!", "gsub!"
    };
    size_t i = 0;
    while (i < sizeof methods / sizeof *methods && !rn_name_is(name, methods[i])) ++i;
    if (i == sizeof methods / sizeof *methods) return false;
    String *s = recv.as.str;
    if (!writable(L, s)) return false;
    String *op = rn_string(L, name->data, name->len - 1);
    if (!op) return false;
    bool reverse = rn_name_is(op, "reverse");
    bool changed_if_match = rn_name_is(op, "sub") || rn_name_is(op, "gsub") ||
                            rn_name_is(op, "tr") || rn_name_is(op, "tr_s");
    Value next;
    if (!rn_str_transform(L, recv, op, argc, argv, block, &next)) return false;
    /* A block can freeze the receiver before the replacement is ready. */
    if (!writable(L, s)) return false;
    String *result = next.as.str;
    if (result == s || (!reverse && !changed_if_match && s->len == result->len &&
                       !memcmp(s->data, result->data, s->len))) {
        *out = rn_nil();
        return true;
    }
    adopt(L, s, result);
    *out = recv;
    return true;
}

static bool string_splice(RN_METHOD_ARGS) {
    (void)block;
    String *s = recv.as.str;
    bool deleting = rn_name_is(name, "slice!");
    bool insert = rn_name_is(name, "insert");
    bool prepend = rn_name_is(name, "prepend");
    int keys = prepend ? 0 : argc - (deleting ? 0 : 1);
    if (!prepend && (keys < 1 || keys > (insert ? 1 : 2)))
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments for string edit");
    if (!writable(L, s)) return false;
    size_t begin = 0, end = 0;
    if (!prepend && !rn_str_span(L, s, keys, argv, insert, deleting, &begin, &end))
        return false;
    if (begin == SIZE_MAX) {
        *out = rn_nil();
        return true;
    }
    size_t total = s->len - (end - begin);
    for (int i = keys; i < argc; ++i) {
        if (argv[i].type != RN_STRING) return rn_fail(L, RN_TYPE, "expected string replacement");
        if (argv[i].as.str->len > UINT32_MAX - sizeof(String) - 1 - total)
            return rn_fail(L, RN_MEMORY, "string too long");
        total += argv[i].as.str->len;
    }
    if (!rn_charge(L, total)) return false;
    String *result = rn_string_new(L, total);
    if (!result) return false;
    memcpy(result->data, s->data, begin);
    size_t pos = begin;
    for (int i = keys; i < argc; ++i) {
        const String *part = argv[i].as.str;
        memcpy(result->data + pos, part->data, part->len);
        pos += part->len;
    }
    memcpy(result->data + pos, s->data + end, s->len - end);
    rn_string_seal(result);
    if (deleting) {
        *out = rn_str(L, s->data + begin, end - begin);
        if (out->type != RN_STRING) return false;
    } else *out = insert || prepend ? recv : argv[keys];
    adopt(L, s, result);
    return true;
}

/* Positions are converted first. A to_int or to_str callback may change
 * either string, so no offsets or data pointers can survive conversion. */
typedef struct { int64_t start, length; bool range, exclusive; } ByteSpan;

static bool byte_span_args(rn_State *L, const Value *args, bool ranged, ByteSpan *span) {
    if (!ranged)
        return rn_str_as_long(L, args[0], &span->start) &&
               rn_str_as_long(L, args[1], &span->length);
    if (args[0].type != RN_RANGE_VALUE) return rn_fail(L, RN_TYPE, "expected Range");
    const Range *range = args[0].as.range;
    *span = (ByteSpan){0, INT64_MAX, true, range->exclusive};
    return (range->start.type == RN_NIL || rn_str_as_long(L, range->start, &span->start)) &&
           (range->end.type == RN_NIL || rn_str_as_long(L, range->end, &span->length));
}

static bool byte_positions(rn_State *L, const String *s, ByteSpan span,
                           size_t *start, size_t *len) {
    int64_t size = (int64_t)s->len;
    int64_t i = span.start, n = span.length;
    if (i < 0) i += size;
    if (i < 0 || i > size)
        return rn_fail(L, span.range ? RN_RANGE : RN_INDEX, "index out of string");
    if (span.range) {
        if (n < 0) n += size;
        if (!span.exclusive && n < size) ++n;
        n = n > i ? n - i : 0;
    } else if (n < 0) return rn_fail(L, RN_INDEX, "negative byte length");
    if (n > size - i) n = size - i;
    *start = (size_t)i;
    *len = (size_t)n;
    return true;
}

static bool byte_splice(rn_State *L, String *s, int argc, const Value *argv, Value *out) {
    if (argc != 2 && argc != 3 && argc != 5)
        return rn_fail(L, RN_ARGUMENT, "bytesplice expects 2, 3 or 5 arguments");
    bool ranged = argc == 2 || (argc == 3 && !num_is_int(argv[0]));
    int source = ranged ? 1 : 2;
    ByteSpan dst = {0}, src = {0, INT64_MAX, false, false};
    size_t pos, removed, from, count;
    if (!byte_span_args(L, argv, ranged, &dst)) return false;
    /* Ruby checks both range bounds before testing character boundaries.
     * A later coercion can still change lengths, so revalidate the target. */
    if (ranged && !byte_positions(L, s, dst, &pos, &removed)) return false;
    if (argc > source + 1 && !byte_span_args(L, argv + source + 1, ranged, &src))
        return false;
    const String *part = rn_str_as_string(L, argv[source]);
    if (!part || !byte_positions(L, s, dst, &pos, &removed) ||
        !byte_positions(L, part, src, &from, &count) ||
        !rn_str_check_boundary(L, s, pos) || !rn_str_check_boundary(L, s, pos + removed) ||
        !rn_str_check_boundary(L, part, from) || !rn_str_check_boundary(L, part, from + count) ||
        !writable(L, s)) return false;
    size_t keep = s->len - removed;
    if (count > UINT32_MAX - sizeof(String) - 1 - keep)
        return rn_fail(L, RN_MEMORY, "string too long");
    size_t size = keep + count;
    if (!rn_charge(L, size)) return false;

    /* Reuse existing private capacity. When the source is the receiver,
     * Ruby reads the requested bytes after moving the tail. Preserve all
     * original bytes until then, including bytes beyond a shortened end. */
    String *data = s->storage ? s->storage : s;
    if (size > data->obj.size - sizeof(String) - 1) {
        data = rn_string_new(L, size);
        if (!data) return false;
        memcpy(data->data, s->data, s == part ? s->len : pos);
    }
    memmove(data->data + pos + count, s->data + pos + removed, keep - pos);
    const char *source_bytes = s == part ? data->data : part->data;
    memmove(data->data + pos, source_bytes + from, count);
    data->len = size;
    data->data[size] = '\0';
    rn_string_seal(data);
    if (data != s) adopt(L, s, data);
    *out = rn_obj(RN_STRING, s);
    return true;
}

bool rn_str_mutate(RN_METHOD_ARGS) {
    String *s = recv.as.str;
    if (rn_name_is(name, "[]=") || rn_name_is(name, "insert") ||
        rn_name_is(name, "prepend") || rn_name_is(name, "slice!"))
        return string_splice(L, recv, name, argc, argv, block, out);
    if (rn_name_is(name, "bytesplice"))
        return byte_splice(L, s, argc, argv, out);
    if (rn_name_is(name, "setbyte")) {
        if (argc != 2) return rn_fail(L, RN_ARGUMENT, "setbyte expects two arguments");
        int64_t i;
        Value n = argv[1];
        if (!rn_str_as_long(L, argv[0], &i)) return false;
        if (n.type == RN_FLOAT) {
            if (!num_double_int(L, n.as.f, &n)) return false;
        } else if (!rn_str_as_integer(L, n, &n)) return false;
        if (i < 0) i += (int64_t)s->len;
        if (i < 0 || (uint64_t)i >= s->len) return rn_fail(L, RN_INDEX, "index out of string");
        if (!writable(L, s) || !rn_charge(L, s->len)) return false;
        ((unsigned char *)s->data)[i] = low_byte(n);
        rn_string_seal(s);
        if (s->storage) {
            s->storage->hash = s->hash;
            s->storage->chars = 0;
        }
        *out = argv[1];
        return true;
    }
    if (rn_name_is(name, "succ!") || rn_name_is(name, "next!")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        if (!writable(L, s)) return false;
        if (s->len) {
            String *next = rn_str_successor(L, s);
            if (!next) return false;
            adopt(L, s, next);
        }
        *out = recv;
        return true;
    }
    if (name->len && name->data[name->len - 1] == '!')
        return mutate_transform(L, recv, name, argc, argv, block, out);
    bool shift = rn_name_is(name, "<<");
    bool raw = rn_name_is(name, "append_as_bytes");
    if (shift || raw || rn_name_is(name, "concat")) {
        if (shift && argc != 1) return rn_fail(L, RN_ARGUMENT, "<< expects one argument");
        if (!writable(L, s) || !mutate_append(L, s, argc, argv, raw)) return false;
    } else if (rn_name_is(name, "clear")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "clear expects no arguments");
        if (!writable(L, s)) return false;
        rn_gc_preserve(L, rn_obj(RN_STRING, s->storage));
        s->storage = NULL;
        s->data = s->bytes;
        s->data[0] = '\0';
        s->len = 0;
        rn_string_seal(s);
        s->chars = UINT16_MAX;
    } else if (rn_name_is(name, "replace")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "replace expects one argument");
        if (argv[0].type != RN_STRING) return rn_fail(L, RN_TYPE, "expected String");
        if (!writable(L, s)) return false;
        String *other = argv[0].as.str;
        if (other != s) {
            if (!rn_charge(L, other->len)) return false;
            String *copy = rn_string(L, other->data, other->len);
            if (!copy) return false;
            adopt(L, s, copy);
        }
    } else return false;
    *out = recv;
    return true;
}
