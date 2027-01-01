#include "str.h"

static bool utf8_scalar(uint32_t cp) {
    return cp <= 0x10ffff && (cp < 0xd800 || cp > 0xdfff);
}

/* Invalid bytes count as individual characters, including incomplete tails. */
size_t rn_u8_next(const char *data, size_t len, uint32_t *cp) {
    if (!len) return 0;
    const unsigned char *s = (const unsigned char *)data;
    uint32_t value = s[0];
    if (value < 0x80) {
        if (cp) *cp = value;
        return 1;
    }
    if (value < 0xc2 || value > 0xf4) goto invalid;
    size_t n = value < 0xe0 ? 2 : value < 0xf0 ? 3 : 4;
    if (n > len) goto invalid;
    value &= 0x7fu >> n;
    for (size_t i = 1; i < n; ++i) {
        if ((s[i] & 0xc0) != 0x80) goto invalid;
        value = (value << 6) | (s[i] & 0x3f);
    }
    if ((n == 3 && value < 0x800) || (n == 4 && value < 0x10000) ||
        !utf8_scalar(value)) goto invalid;
    if (cp) *cp = value;
    return n;

invalid:
    if (cp) *cp = UINT32_MAX;
    return 1;
}

static size_t count_suffix(const char *data, size_t len, size_t count) {
    for (size_t i = count; i < len; ++count)
        i += (unsigned char)data[i] < 0x80 ? 1 : rn_u8_next(data + i, len - i, NULL);
    return count;
}

size_t rn_u8_count(const char *data, size_t len) {
    return count_suffix(data, len, rn_u8_ascii_prefix(data, len));
}

size_t rn_str_measure(String *s) {
    size_t prefix = rn_u8_ascii_prefix(s->data, s->len);
    size_t count = count_suffix(s->data, s->len, prefix);
    if (prefix == s->len) s->chars = UINT16_MAX;
    else if (count < UINT16_MAX) s->chars = (uint16_t)count;
    return count;
}

size_t rn_u8_offset(const char *data, size_t len, size_t index) {
    if (index >= len) return len;
    size_t i = rn_u8_ascii_prefix(data, index);
    index -= i;
    while (i < len && index) {
        i += (unsigned char)data[i] < 0x80 ? 1 : rn_u8_next(data + i, len - i, NULL);
        --index;
    }
    return i;
}

size_t rn_u8_encode(uint32_t cp, char out[4]) {
    if (!utf8_scalar(cp)) return 0;
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    unsigned char *s = (unsigned char *)out;
    size_t n = cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    for (size_t i = n - 1; i > 0; --i) {
        s[i] = (unsigned char)(0x80 | (cp & 0x3f));
        cp >>= 6;
    }
    s[0] = (unsigned char)((n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0) | cp);
    return n;
}
