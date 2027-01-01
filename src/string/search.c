#include "str.h"

static bool edge(rn_State *L, const String *s, bool prefix, int argc,
                 const Value *argv, Value *out) {
    for (int i = 0; i < argc; ++i) {
        const String *p = rn_str_as_string(L, argv[i]);
        if (!p) return false;
        if (s->len < p->len) continue;
        if (!rn_charge(L, p->len)) return false;
        size_t boundary = prefix ? p->len : s->len - p->len;
        if (!rn_str_boundary(s, boundary) && !(prefix && rn_str_valid(p))) continue;
        if (!memcmp(p->data, s->data + (prefix ? 0 : boundary), p->len)) {
            *out = rn_bool(true);
            return true;
        }
    }
    *out = rn_bool(false);
    return true;
}

static bool partition(rn_State *L, const String *s, size_t len, const char *hit,
                      bool reverse, Value *out) {
    size_t first = hit ? (size_t)(hit - s->data) : reverse ? 0 : s->len;
    size_t mid = hit ? len : 0;
    size_t end = first + mid;
    if (!rn_charge(L, s->len)) return false;
    Array *a = rn_array(L, 3);
    if (!a || !rn_str_emit(L, a, rn_nil(), rn_str(L, s->data, first)) ||
        !rn_str_emit(L, a, rn_nil(), rn_str(L, s->data + first, mid)) ||
        !rn_str_emit(L, a, rn_nil(), rn_str(L, s->data + end, s->len - end))) return false;
    *out = rn_obj(RN_ARRAY, a);
    return true;
}

bool rn_str_search(RN_METHOD_ARGS) {
    (void)block;
    const String *s = recv.as.str;
    bool prefix = rn_name_is(name, "start_with?");
    if (prefix || rn_name_is(name, "end_with?"))
        return edge(L, s, prefix, argc, argv, out);
    if (recv.type != RN_STRING) return false;
    bool include = rn_name_is(name, "include?");
    bool part = rn_name_is(name, "partition") || rn_name_is(name, "rpartition");
    bool byte_reverse = rn_name_is(name, "byterindex");
    bool bytes = byte_reverse || rn_name_is(name, "byteindex");
    bool reverse = byte_reverse || rn_name_is(name, "rindex") || rn_name_is(name, "rpartition");
    if (!include && !part && !reverse && !bytes && !rn_name_is(name, "index")) return false;
    if (argc < 1 || argc > (include || part ? 1 : 2))
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments for string search");
    *out = rn_nil();
    int64_t offset = 0;
    if (argc == 2 && !rn_str_as_long(L, argv[1], &offset)) return false;
    /* A conversion can resize the receiver. Recompute offsets afterwards. */
    if (bytes && (offset < -(int64_t)s->len || (!reverse && offset > (int64_t)s->len)))
        return true;
    const String *key = rn_str_as_string(L, argv[0]);
    if (!key) return false;
    size_t start = reverse ? s->len : 0;
    if (argc == 2) {
        if (!bytes && !rn_charge(L, s->len)) return false;
        int64_t count = (int64_t)(bytes ? s->len : rn_str_length(recv.as.str));
        if (offset < 0) offset += count;
        if (offset < 0 || (!reverse && offset > count)) return true;
        start = offset >= count ? s->len : (size_t)offset;
        if (bytes) {
            if (!rn_str_check_boundary(L, s, start)) return false;
        } else if ((size_t)count != s->len) start = rn_u8_offset(s->data, s->len, start);
    }
    if (!rn_charge(L, key->len)) return false;
    if (!rn_str_valid(key)) {
        if (part) return partition(L, s, 0, NULL, reverse, out);
        if (include) *out = rn_bool(false);
        return true;
    }
    const char *hit = NULL;
    if (!reverse) hit = rn_str_find(L, s->data + start, s->len - start, key->data, key->len);
    else if (key->len <= s->len) {
        if (start > s->len - key->len) start = s->len - key->len;
        for (size_t i = start + 1; i > 0; --i) {
            if (!rn_charge(L, 1)) return false;
            const char *q = s->data + i - 1;
            if (!key->len || *q == key->data[0]) {
                if (!rn_charge(L, key->len)) return false;
                if (!memcmp(q, key->data, key->len)) { hit = q; break; }
            }
        }
    }
    if (L->status != RN_OK) return false;
    if (part) return partition(L, s, key->len, hit, reverse, out);
    if (include) *out = rn_bool(hit != NULL);
    else if (hit) {
        size_t position = (size_t)(hit - s->data);
        if (!bytes && !rn_charge(L, position)) return false;
        *out = rn_int((int64_t)(bytes ? position : rn_u8_count(s->data, position)));
    }
    return true;
}
