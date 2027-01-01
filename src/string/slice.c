#include "str.h"
#include "object/object.h"

/* Coercion may run arbitrary Ruby. Do it before borrowing spans or checking
 * lengths. Consume a converted value before the next callback, or root it. */
static bool implicit_conversion(rn_State *L, Value v, const char *hook, Value *result) {
    if (v.type == RN_OBJECT || v.type == RN_CLASS) {
        String *key = rn_string(L, hook, strlen(hook));
        if (!key) return false;
        Class *owner;
        Value method;
        if (obj_lookup(L, v, key, &owner, &method) && rn_truthy(method))
            return obj_invoke(L, v, owner, method, 0, NULL, rn_nil(), result);
        if (L->status != RN_OK) return false;
    }
    return rn_fail(L, RN_TYPE, "expected a value supporting %s", hook);
}

const String *rn_str_as_string(rn_State *L, Value v) {
    if (v.type != RN_STRING && !implicit_conversion(L, v, "to_str", &v)) return NULL;
    if (v.type == RN_STRING) return v.as.str;
    rn_fail(L, RN_TYPE, "to_str must return a String");
    return NULL;
}

bool rn_str_as_integer(rn_State *L, Value v, Value *n) {
    if (v.type != RN_INTEGER && v.type != RN_BIGINT &&
        !implicit_conversion(L, v, "to_int", &v)) return false;
    if (v.type != RN_INTEGER && v.type != RN_BIGINT)
        return rn_fail(L, RN_TYPE, "to_int must return an Integer");
    *n = v;
    return true;
}

bool rn_str_check_boundary(rn_State *L, const String *s, size_t pos) {
    return rn_str_boundary(s, pos) ||
           rn_fail(L, RN_INDEX, "offset %zu does not land on character boundary", pos);
}

static bool slice_index(rn_State *L, Value v, int64_t *index) {
    if (v.type == RN_INTEGER) {
        *index = v.as.i;
    } else if (v.type == RN_FLOAT && v.as.f >= -0x1p63 && v.as.f < 0x1p63) {
        *index = (int64_t)v.as.f;
    } else if (v.type == RN_BIGINT || v.type == RN_FLOAT) {
        return rn_fail(L, RN_RANGE, "string index out of range");
    } else {
        return rn_fail(L, RN_TYPE, "expected integer string index");
    }
    return true;
}

bool rn_str_as_long(rn_State *L, Value v, int64_t *n) {
    if (v.type != RN_FLOAT && !rn_str_as_integer(L, v, &v)) return false;
    return slice_index(L, v, n);
}

/* Replace and insert use character positions. Return byte offsets to the
 * caller only after validating both boundaries against the original string.
 * SIZE_MAX signals a missing segment for slice!, which returns nil. */
bool rn_str_span(rn_State *L, const String *s, int argc, const Value *argv,
                 bool insert, bool deleting, size_t *first, size_t *last) {
    *first = SIZE_MAX;
    if (!insert && argc == 1 && argv[0].type == RN_STRING) {
        const String *key = argv[0].as.str;
        const char *p = rn_str_find(L, s->data, s->len, key->data, key->len);
        if (L->status != RN_OK) return false;
        if (!p) return deleting || rn_fail(L, RN_INDEX, "string not matched");
        *first = (size_t)(p - s->data);
        *last = *first + key->len;
        return true;
    }
    if (!rn_charge(L, s->len)) return false;
    int64_t length = (int64_t)rn_u8_count(s->data, s->len);
    const Range *range = !insert && argc == 1 && argv[0].type == RN_RANGE_VALUE
                       ? argv[0].as.range : NULL;
    int64_t start = 0, count = insert ? 0 : 1;
    if (range) {
        if (range->start.type != RN_NIL && !slice_index(L, range->start, &start)) return false;
    } else if (!slice_index(L, argv[0], &start)) return false;
    if (start < 0) start += length + (insert ? 1 : 0);
    if (start < 0 || start > length)
        return deleting || rn_fail(L, range ? RN_RANGE : RN_INDEX, "index out of string");
    if (range) {
        int64_t end = length;
        if (range->end.type != RN_NIL && !slice_index(L, range->end, &end)) return false;
        if (end < 0) end += length;
        if (!range->exclusive && end < length) ++end;
        count = end > start ? end - start : 0;
    } else if (argc == 2) {
        if (!slice_index(L, argv[1], &count)) return false;
        if (count < 0) return deleting || rn_fail(L, RN_INDEX, "negative string length");
    } else if (deleting && start == length) return true;
    if (count > length - start) count = length - start;
    *first = rn_u8_offset(s->data, s->len, (size_t)start);
    *last = *first + rn_u8_offset(s->data + *first, s->len - *first, (size_t)count);
    return true;
}

static bool substring(rn_State *L, const String *s, const String *key, Value *out) {
    if (key->len > s->len) return true;
    if (!rn_charge(L, key->len)) return false;
    /* A partial character from byteslice is not a character match. */
    if (!rn_str_valid(key)) return true;
    const char *hit = rn_str_find(L, s->data, s->len, key->data, key->len);
    if (hit) *out = rn_str(L, hit, key->len);
    return L->status == RN_OK;
}

bool rn_str_slice(RN_METHOD_ARGS) {
    (void)block;
    bool getbyte = rn_name_is(name, "getbyte");
    bool bytes = getbyte || rn_name_is(name, "byteslice");
    bool chr = rn_name_is(name, "chr");
    if (!bytes && !chr && !rn_name_is(name, "[]") && !rn_name_is(name, "slice"))
        return false;
    if (recv.type != RN_STRING && (recv.type != RN_SYMBOL || bytes || chr))
        return false;
    const String *s = recv.as.str;
    if (chr) {
        if (argc != 0) return rn_fail(L, RN_ARGUMENT, "chr expects no arguments");
        *out = rn_str(L, s->data, rn_u8_next(s->data, s->len, NULL));
        return L->status == RN_OK;
    }
    if (argc < 1 || argc > (getbyte ? 1 : 2))
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments for string index");

    *out = rn_nil();
    if (!bytes && argc == 1 && argv[0].type == RN_STRING)
        return substring(L, s, argv[0].as.str, out);

    const Range *range = argc == 1 && !getbyte && argv[0].type == RN_RANGE_VALUE
                         ? argv[0].as.range : NULL;
    int64_t start = 0, end = INT64_MAX, count = 1;
    if (range) {
        if (range->start.type != RN_NIL && !slice_index(L, range->start, &start)) return false;
        if (range->end.type != RN_NIL && !slice_index(L, range->end, &end)) return false;
    } else {
        if (!rn_str_as_long(L, argv[0], &start)) return false;
        if (argc == 2 && !rn_str_as_long(L, argv[1], &count)) return false;
        if (count < 0) return true;
    }

    /* Byte length is an upper bound on character count. Only relative
     * positions require a full count before locating the requested span. */
    if (s->len > INT64_MAX) return rn_fail(L, RN_RANGE, "string too long");
    int64_t limit = (int64_t)s->len;
    bool relative = start < 0 || end < 0;
    if (!bytes && relative) {
        if (!rn_charge(L, s->len)) return false;
        limit = (int64_t)rn_u8_count(s->data, s->len);
    }
    if (start < 0) start += limit;
    bool single = !range && argc == 1;
    if (start < 0 || start > limit || (single && start == limit)) return true;
    if (getbyte) {
        *out = rn_int((unsigned char)s->data[start]);
        return true;
    }
    if (range) {
        if (end < 0) end += limit;
        if (!range->exclusive && end < limit) ++end;
        count = end > start ? end - start : 0;
    }
    if (count > limit - start) count = limit - start;

    size_t offset = (size_t)start, len = (size_t)count;
    if (!rn_charge(L, bytes ? len : offset + len)) return false;
    if (!bytes) {
        offset = rn_u8_offset(s->data, s->len, offset);
        /* rn_u8_offset clips to the end. A span starting there is empty,
         * whereas one starting beyond the last position yields nil. */
        if (offset == s->len) {
            if (single) return true;
            if (!relative && (size_t)start != rn_u8_count(s->data, s->len)) return true;
        }
        len = rn_u8_offset(s->data + offset, s->len - offset, len);
    }
    *out = rn_str(L, s->data + offset, len);
    return L->status == RN_OK;
}
