#include "str.h"

typedef enum { LOWER, UPPER, SWAP, TITLE, FOLD } Mapping;

static unsigned char ascii_lower(unsigned char c) {
    return c >= 'A' && c <= 'Z' ? (unsigned char)(c + 32) : c;
}

static bool ascii_only(const String *s) {
    return rn_u8_ascii_prefix(s->data, s->len) == s->len;
}

/* Common one-to-one letter pairs. Avoid host locales and their global state.
 * Unlisted codepoints pass through unchanged. */
static uint32_t simple_case(uint32_t c, bool upper) {
    if (c < 128) {
        if (!upper) return ascii_lower((unsigned char)c);
        return c >= 'a' && c <= 'z' ? c - 32 : c;
    }
    static const struct { uint16_t up, low, count; } pairs[] = {
        {0xc0,0xe0,23}, {0xd8,0xf8,7}, {0x178,0xff,1},
        {0x386,0x3ac,1}, {0x388,0x3ad,3}, {0x38c,0x3cc,1}, {0x38e,0x3cd,2},
        {0x391,0x3b1,17}, {0x3a3,0x3c3,9}, {0x400,0x450,16}, {0x410,0x430,32},
        {0x531,0x561,38}, {0x1c90,0x10d0,43}, {0x1cbd,0x10fd,3},
        {0x2160,0x2170,16}, {0x24b6,0x24d0,26}, {0xff21,0xff41,26}
    };
    static const struct { uint16_t first, last; } alternating[] = {
        {0x100,0x12f}, {0x132,0x137}, {0x139,0x148}, {0x14a,0x177},
        {0x179,0x17e}, {0x1cd,0x1dc}, {0x1de,0x1ef}, {0x1f8,0x21f},
        {0x222,0x233}, {0x460,0x481}, {0x48a,0x4bf}, {0x4c1,0x4ce},
        {0x4d0,0x52f}, {0x1e00,0x1e95}, {0x1ea0,0x1eff}
    };
    for (size_t i = 0; i < sizeof pairs / sizeof *pairs; i++) {
        uint32_t start = upper ? pairs[i].low : pairs[i].up;
        if (c >= start && c - start < pairs[i].count)
            return (upper ? pairs[i].up : pairs[i].low) + (c - start);
    }
    for (size_t i = 0; i < sizeof alternating / sizeof *alternating; i++) {
        uint32_t first = alternating[i].first;
        if (c >= first && c <= alternating[i].last)
            return c - ((c - first) & 1u) + !upper;
    }
    return c;
}

/* ASCII case operations have a known result length. Write directly into
 * the final allocation, including for symbols and the :ascii option. */
static bool ascii_case(rn_State *L, Value recv, Mapping mode, Value *out) {
    const String *s = recv.as.str;
    if (!rn_charge(L, s->len)) return false;
    String *result = rn_string_new(L, s->len);
    if (!result) return false;
    const unsigned char *src = (const unsigned char *)s->data;
    unsigned char *dst = (unsigned char *)result->data;
    if (mode == UPPER) {
        for (size_t i = 0; i < s->len; ++i)
            dst[i] = src[i] >= 'a' && src[i] <= 'z' ? (unsigned char)(src[i] - 32) : src[i];
    } else if (mode == SWAP) {
        for (size_t i = 0; i < s->len; ++i) {
            unsigned char c = ascii_lower(src[i]);
            dst[i] = c >= 'a' && c <= 'z' ? (unsigned char)(src[i] ^ 32) : src[i];
        }
    } else {
        for (size_t i = 0; i < s->len; ++i) dst[i] = ascii_lower(src[i]);
        if (mode == TITLE && s->len && dst[0] >= 'a' && dst[0] <= 'z')
            dst[0] = (unsigned char)(dst[0] - 32);
    }
    rn_string_seal(result);
    result->frozen = recv.type == RN_SYMBOL;
    *out = rn_obj(recv.type, result);
    return true;
}

static bool case_transform(rn_State *L, StrBuf *buf, const String *s, Mapping mode,
                           bool turkic) {
    for (size_t i = 0; i < s->len;) {
        uint32_t c = (unsigned char)s->data[i];
        size_t n = 1;
        if (c >= 128) {
            n = rn_u8_next(s->data + i, s->len - i, &c);
            if (c == UINT32_MAX)
                return rn_fail(L, RN_ARGUMENT, "input string invalid");
        }

        bool title = mode == TITLE && i == 0;
        bool upper = mode == UPPER || title;
        bool lower = mode == LOWER || mode == FOLD || (mode == TITLE && !title);
        i += n;
        if (mode == FOLD && (c == 0xdf || c == 0x1e9e)) {
            if (!sb_add(L, buf, "ss", 2)) return false;
            continue;
        }
        if (!lower && c == 0xdf) {
            if (!sb_add(L, buf, title ? "Ss" : "SS", 2)) return false;
            continue;
        }
        if (!upper && c == 0x130 && !turkic) {
            if (!sb_add(L, buf, "i\xcc\x87", 3)) return false;
            continue;
        }
        if (turkic && !lower && c == 'i') c = 0x130;
        else if (turkic && !upper && c == 'I') c = 0x131;
        else if (!upper && c == 0x130) c = 'i';
        else if (!upper && c == 0x1e9e) c = 0xdf;
        else if (!upper && c == 0x212a) c = 'k';
        else if (!upper && c == 0x212b) c = 0xe5;
        else if (!lower && c == 0x131) c = 'I';
        else if (!lower && c == 0x17f) c = 'S';
        else if (!lower && c == 0x3c2) c = 0x3a3;
        else if (!lower && c == 0xb5) c = 0x39c;
        else if (mode == FOLD && c == 0x17f) c = 's';
        else if (mode == FOLD && c == 0x3c2) c = 0x3c3;
        else if (mode == FOLD && c == 0xb5) c = 0x3bc;
        else {
            uint32_t mapped = simple_case(c, upper);
            c = mode == SWAP && mapped == c ? simple_case(c, true) : mapped;
        }

        char bytes[4];
        size_t len = rn_u8_encode(c, bytes);
        if (!sb_add(L, buf, bytes, len)) return false;
    }
    return true;
}

static bool compare_case(rn_State *L, String *a, String *b, bool fold, Value *out) {
    if (!rn_charge(L, a->len) || !rn_charge(L, b->len)) return false;
    if (!fold || (ascii_only(a) && ascii_only(b))) {
        size_t n = a->len < b->len ? a->len : b->len;
        int cmp = 0;
        for (size_t i = 0; i < n && !cmp; i++)
            cmp = ascii_lower((unsigned char)a->data[i]) - ascii_lower((unsigned char)b->data[i]);
        if (fold) *out = rn_bool(!cmp && a->len == b->len);
        else *out = rn_int(cmp ? (cmp > 0 ? 1 : -1) : (a->len > b->len) - (a->len < b->len));
        return true;
    }

    StrBuf x = {0}, y = {0};
    bool ok = case_transform(L, &x, a, FOLD, false) &&
              case_transform(L, &y, b, FOLD, false);
    if (ok) *out = rn_bool(x.len == y.len && (!x.len || !memcmp(x.data, y.data, x.len)));
    sb_free(L, &x);
    sb_free(L, &y);
    return ok;
}

bool rn_str_case(RN_METHOD_ARGS) {
    (void)block;
    if (!rn_isstr(recv)) return false;
    String *s = recv.as.str;
    if (rn_name_is(name, "casecmp") || rn_name_is(name, "casecmp?")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        if (argv[0].type != recv.type) {
            *out = rn_nil();
            return true;
        }
        return compare_case(L, s, argv[0].as.str, rn_name_is(name, "casecmp?"), out);
    }
    StrBuf buf = {0};
    if (recv.type == RN_STRING && rn_name_is(name, "reverse")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        /* Account for reading and writing the full byte span. */
        if (!rn_charge(L, (uint64_t)s->len * 2)) return false;
        String *result = rn_string_new(L, s->len);
        if (!result) return false;
        for (size_t i = 0; i < s->len;) {
            if ((unsigned char)s->data[i] < 128) {
                result->data[s->len - i - 1] = s->data[i];
                ++i;
                continue;
            }
            size_t n = rn_u8_next(s->data + i, s->len - i, NULL);
            memcpy(result->data + (s->len - i - n), s->data + i, n);
            i += n;
        }
        rn_string_seal(result);
        *out = rn_obj(RN_STRING, result);
        return true;
    }

    Mapping mode;
    if (rn_name_is(name, "upcase")) mode = UPPER;
    else if (rn_name_is(name, "downcase")) mode = LOWER;
    else if (rn_name_is(name, "swapcase")) mode = SWAP;
    else if (rn_name_is(name, "capitalize")) mode = TITLE;
    else return false;

    bool ascii = false, turkic = false, lithuanian = false;
    if (argc > 2) return rn_fail(L, RN_ARGUMENT, "expected up to two options");
    for (int i = 0; i < argc; i++) {
        if (argv[i].type != RN_SYMBOL) return rn_fail(L, RN_ARGUMENT, "invalid option");
        String *opt = argv[i].as.str;
        if (argc == 1 && rn_name_is(opt, "ascii")) ascii = true;
        else if (argc == 1 && rn_name_is(opt, "fold") && mode == LOWER) mode = FOLD;
        else if (!turkic && rn_name_is(opt, "turkic")) turkic = true;
        else if (!lithuanian && rn_name_is(opt, "lithuanian")) lithuanian = true;
        else return rn_fail(L, RN_ARGUMENT, "invalid option");
    }
    if (!rn_charge(L, s->len)) return false;
    if (ascii || (!turkic && ascii_only(s))) return ascii_case(L, recv, mode, out);
    if (!case_transform(L, &buf, s, mode, turkic)) {
        sb_free(L, &buf);
        return false;
    }
    if (recv.type == RN_STRING) return sb_finish(L, &buf, out);
    *out = rn_symbol(L, buf.len ? buf.data : "", buf.len);
    sb_free(L, &buf);
    return out->type == RN_SYMBOL;
}
