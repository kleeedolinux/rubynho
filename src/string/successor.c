#include "str.h"
#include "successor_data.h"

/* Move by one complete UTF-8 character, or by one byte if malformed. */
static uint32_t successor_prev(const char *data, size_t *end) {
    size_t pos = *end - 1;
    unsigned char last = (unsigned char)data[pos];
    if (last < 128) {
        *end = pos;
        return last;
    }
    while (pos && *end - pos < 4 && ((unsigned char)data[pos] & 0xc0) == 0x80) --pos;
    uint32_t cp;
    size_t width = rn_u8_next(data + pos, *end - pos, &cp);
    if (width == *end - pos) {
        *end = pos;
        return cp;
    }
    --*end;
    return UINT32_MAX;
}

/* Return the next codepoint, or zero if the character is a separator.
 * A wrap inserts the beginning of the run, plus one for decimal carries.
 * Ruby skips a single gap when advancing, but wraps within the final
 * contiguous run. An isolated letter with no successor is skipped. */
static uint32_t successor_range(uint32_t cp, const uint16_t ranges[][2],
                                const uint16_t offsets[], bool digit, uint32_t *carry) {
    size_t plane = cp >> 16;
    size_t lo = offsets[plane], hi = offsets[plane + 1];
    uint32_t low = cp & 0xffff;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t first = ranges[mid][0], last = ranges[mid][1];
        if (low < first) hi = mid;
        else if (low > last) lo = mid + 1;
        else {
            if (low < last) return cp + 1;
            if (mid + 1 < offsets[plane + 1] && ranges[mid + 1][0] == low + 2)
                return cp + 2;
            if (first == last) return 0;
            uint32_t start = cp - low + first;
            *carry = start + (digit ? 1u : 0u);
            return start;
        }
    }
    return 0;
}

static uint32_t successor_alnum(uint32_t cp, uint32_t *carry) {
    if (cp < 128) {
        if (cp == '9') { *carry = '1'; return '0'; }
        if (cp == 'z') { *carry = 'a'; return 'a'; }
        if (cp == 'Z') { *carry = 'A'; return 'A'; }
        if ((cp >= 'a' && cp < 'z') || (cp >= 'A' && cp < 'Z') ||
            (cp >= '0' && cp < '9')) return cp + 1;
        return 0;
    }
    if (cp >= 0x40000) return 0;
    uint32_t next = successor_range(cp, successor_alpha, successor_alpha_offsets, false, carry);
    return next ? next : successor_range(cp, successor_digit, successor_digit_offsets, true, carry);
}

/* Without any alphanumeric characters, roll over within the current
 * encoded width. Skip the surrogate interval to keep UTF-8 well formed. */
static uint32_t successor_scalar(uint32_t cp, uint32_t *carry) {
    switch (cp) {
    case 0x7f: *carry = 1; return 0;
    case 0x7ff: *carry = 1; return 0x80;
    case 0xffff: *carry = 1; return 0x800;
    case 0x10ffff: *carry = 1; return 0x10000;
    case 0xd7ff: return 0xe000;
    default: return cp + 1;
    }
}

static bool successor_scan(rn_State *L, String *s, bool alnum) {
    size_t pos = s->len, insert = 0;
    uint32_t carry = 0;
    bool separated = false;
    while (pos) {
        size_t end = pos;
        uint32_t cp = successor_prev(s->data, &pos);
        if (cp == UINT32_MAX) continue;
        uint32_t overflow = 0;
        uint32_t next;
        if (alnum) {
            if (cp >= 128 && !rn_charge(L, 16)) return false;
            next = successor_alnum(cp, &overflow);
            if (!next) {
                separated = true;
                continue;
            }
            /* Adjacent letters and digits propagate carries across types.
             * Punctuation separates ASCII runs of different types. */
            if (separated && carry && carry < 128 && cp < 128 &&
                ((carry == '1') != (cp >= '0' && cp <= '9'))) break;
        } else next = successor_scalar(cp, &overflow);
        char bytes[4];
        size_t n = rn_u8_encode(next, bytes);
        if (n != end - pos) return rn_fail(L, RN_RUNTIME, "invalid successor width");
        memcpy(s->data + pos, bytes, n);
        if (!overflow) return true;
        carry = overflow;
        insert = pos;
        separated = false;
    }

    if (!carry && alnum) return successor_scan(L, s, false);
    char prefix[4];
    size_t n = rn_u8_encode(carry ? carry : 1, prefix);
    memmove(s->data + insert + n, s->data + insert, s->len - insert);
    memcpy(s->data + insert, prefix, n);
    s->len += n;
    return true;
}

String *rn_str_successor(rn_State *L, const String *src) {
    /* Charge the bounded scans and copy before allocating. A carry can
     * insert at most one UTF-8 scalar, anywhere in the string. */
    if (!rn_charge(L, 1 + 3 * (uint64_t)src->len)) return NULL;
    if (!src->len) return rn_string(L, "", 0);
    if (src->len > UINT32_MAX - sizeof(String) - 5) {
        rn_fail(L, RN_MEMORY, "string too long");
        return NULL;
    }
    String *s = rn_string_new(L, src->len + 4);
    if (!s) return NULL;
    s->len = src->len;
    memcpy(s->data, src->data, src->len);
    if (!successor_scan(L, s, true)) return NULL;
    s->data[s->len] = '\0';
    rn_string_seal(s);
    return s;
}
