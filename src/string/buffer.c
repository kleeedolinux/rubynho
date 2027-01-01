#include "str.h"

bool sb_add(rn_State *L, StrBuf *b, const char *s, size_t len) {
    if (!len) return true;
    if (len > UINT32_MAX - b->len)
        return rn_fail(L, RN_MEMORY, "string too large");
    if (!rn_charge(L, len)) return false;
    size_t end = b->len + len;
    if (end > b->cap) {
        size_t cap = b->cap ? b->cap : 64;
        if (cap < end && cap <= UINT32_MAX / 2) cap *= 2;
        if (cap < end) cap = end;
        char *p = rn_resize(L, b->data, b->cap, cap);
        if (!p) return false;
        b->data = p;
        b->cap = cap;
    }
    memcpy(b->data + b->len, s, len);
    b->len = end;
    return true;
}

void sb_free(rn_State *L, StrBuf *b) {
    rn_resize(L, b->data, b->cap, 0);
    *b = (StrBuf){0};
}

bool sb_finish(rn_State *L, StrBuf *b, Value *out) {
    *out = rn_str(L, b->data, b->len);
    sb_free(L, b);
    return out->type == RN_STRING;
}

/* Charge for the prefix actually traversed. This keeps repeated searches
 * for adjacent delimiters linear in the input size. Charge full candidate
 * comparisons before memcmp to bound adversarial repeated prefixes. */
const char *rn_str_find(rn_State *L, const char *s, size_t n, const char *sub, size_t m) {
    if (!m) return s;
    if (m > n) return NULL;
    size_t left = n - m + 1;
    while (left) {
        size_t window = left < 4096 ? left : 4096;
        const char *hit = memchr(s, (unsigned char)*sub, window);
        size_t step = hit ? (size_t)(hit - s) + 1 : window;
        if (!rn_charge(L, step + (hit ? m - 1 : 0))) return NULL;
        if (hit && (m == 1 || !memcmp(hit + 1, sub + 1, m - 1))) return hit;
        left -= step;
        s += step;
    }
    return NULL;
}
