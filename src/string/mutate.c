#include "str.h"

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

static size_t part(Value arg, char encoded[4], const char **data) {
    if (arg.type == RN_STRING) {
        *data = arg.as.str->data;
        return arg.as.str->len;
    }
    *data = encoded;
    if (arg.type != RN_INTEGER || arg.as.i < 0 || arg.as.i > 0x10ffff) return 0;
    return rn_u8_encode((uint32_t)arg.as.i, encoded);
}

static bool mutate_append(rn_State *L, String *s, int argc, const Value *argv) {
    /* Validate the entire argument list before writing. Repeated aliases
     * of the receiver must all see the original bytes. */
    size_t len = s->len;
    if (!rn_charge(L, (uint64_t)argc)) return false;
    for (int i = 0; i < argc; ++i) {
        char encoded[4];
        const char *bytes;
        size_t n = part(argv[i], encoded, &bytes);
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
        size_t n = part(argv[i], encoded, &bytes);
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

bool rn_str_mutate(RN_METHOD_ARGS) {
    String *s = recv.as.str;
    if (rn_name_is(name, "[]=") || rn_name_is(name, "insert") ||
        rn_name_is(name, "prepend") || rn_name_is(name, "slice!"))
        return string_splice(L, recv, name, argc, argv, block, out);
    if (rn_name_is(name, "setbyte")) {
        if (argc != 2) return rn_fail(L, RN_ARGUMENT, "setbyte expects two arguments");
        if (argv[0].type != RN_INTEGER || argv[1].type != RN_INTEGER)
            return rn_fail(L, RN_TYPE, "expected integer index and value");
        int64_t i = argv[0].as.i;
        if (i < 0) i += (int64_t)s->len;
        if (i < 0 || (uint64_t)i >= s->len) return rn_fail(L, RN_INDEX, "index out of string");
        if (!writable(L, s) || !rn_charge(L, s->len)) return false;
        ((unsigned char *)s->data)[i] = (unsigned char)argv[1].as.i;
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
    if (shift || rn_name_is(name, "concat")) {
        if (shift && argc != 1) return rn_fail(L, RN_ARGUMENT, "<< expects one argument");
        if (!writable(L, s) || !mutate_append(L, s, argc, argv)) return false;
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
