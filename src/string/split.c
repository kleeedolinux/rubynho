#include "str.h"

static bool split_space(char c) {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

bool rn_str_split(RN_METHOD_ARGS) {
    if (recv.type != RN_STRING || !rn_name_is(name, "split")) return false;
    if (argc > 2) return rn_fail(L, RN_ARGUMENT, "split expects at most two arguments");
    if (argc && argv[0].type != RN_NIL && argv[0].type != RN_STRING)
        return rn_fail(L, RN_TYPE, "expected a String separator");
    if (argc > 1 && argv[1].type != RN_INTEGER)
        return rn_fail(L, RN_TYPE, "expected an integer split limit");
    const String *sep = argc && argv[0].type == RN_STRING ? argv[0].as.str : NULL;
    int64_t limit = argc > 1 ? argv[1].as.i : 0;
    if (limit < INT_MIN || limit > INT_MAX)
        return rn_fail(L, RN_RANGE, "split limit out of range");
    bool words = !sep || rn_name_is(sep, " ");
    const char *s = recv.as.str->data;
    size_t n = recv.as.str->len;
    if (!rn_charge(L, n)) return false;
    Array *a = block.type == RN_NIL ? rn_array(L, 0) : NULL;
    if (L->status != RN_OK) return false;
    size_t pending = 0, start = 0;
    if (words && limit != 1) while (start < n && split_space(s[start])) ++start;
    for (size_t field = 1; n; ++field) {
        size_t end = n, next = n;
        bool last = start == n || (limit > 0 && field == (size_t)limit);
        if (!last) {
            if (words) {
                end = start;
                while (end < n && !split_space(s[end])) ++end;
                next = end;
                while (next < n && split_space(s[next])) ++next;
                last = end == n;
            } else if (!sep->len) {
                next = end = start + rn_u8_next(s + start, n - start, NULL);
            } else {
                const char *hit = rn_str_find(L, s + start, n - start, sep->data, sep->len);
                if (L->status != RN_OK) return false;
                if (!hit) last = true;
                else {
                    end = (size_t)(hit - s);
                    next = end + sep->len;
                }
            }
        }
        /* A zero limit suppresses only trailing empty fields. Delay these
         * so block receivers and arrays observe the same sequence. */
        if (!limit && start == end) ++pending;
        else {
            while (pending) {
                if (!rn_str_emit(L, a, block, rn_str(L, "", 0))) return false;
                --pending;
            }
            if (!rn_str_emit(L, a, block, rn_str(L, s + start, end - start))) return false;
        }
        if (last) break;
        start = next;
    }
    *out = a ? rn_obj(RN_ARRAY, a) : recv;
    return true;
}
