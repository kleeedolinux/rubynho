#include "str.h"

/* Ruby intersects its selectors. Compile just 64 adjacent characters at a
 * time so even a selector spanning all of Unicode uses constant space. */
bool rn_selector_page(rn_State *L, int argc, const Value *argv,
                          uint32_t base, uint64_t *bits) {
    *bits = UINT64_MAX;
    bool first_negated = false;
    for (int k = 0; k < argc; ++k) {
        if (argv[k].type != RN_STRING)
            return rn_fail(L, RN_TYPE, "expected a String selector");
        const String *s = argv[k].as.str;
        if (!rn_charge(L, 1 + s->len)) return false;
        bool negate = s->len > 1 && s->data[0] == '^';
        /* Ruby 4's first positive selector establishes membership above
         * U+00FF only if it is also the first argument. */
        if (!k) first_negated = negate;
        if (base >= 256 && first_negated && !negate) *bits = 0;
        size_t i = negate ? 1 : 0;
        uint64_t mask = 0;
        while (i < s->len) {
            if (s->data[i] == '\\' && s->len - i > 1) ++i;
            uint32_t low, high;
            i += rn_u8_next(s->data + i, s->len - i, &low);
            high = low;
            if (s->len - i > 1 && s->data[i] == '-') {
                ++i;
                i += rn_u8_next(s->data + i, s->len - i, &high);
            }
            if (low == UINT32_MAX || high == UINT32_MAX)
                return rn_fail(L, RN_ARGUMENT, "invalid byte sequence in UTF-8");
            if (low > high)
                return rn_fail(L, RN_ARGUMENT, "invalid range in string transliteration");
            if (high < base || low > base + 63) continue;
            unsigned first = low <= base ? 0 : low - base;
            unsigned last = high >= base + 63 ? 63 : high - base;
            mask |= (UINT64_MAX << first) & (UINT64_MAX >> (63 - last));
        }
        *bits &= negate ? ~mask : mask;
    }
    return true;
}

static bool trim(rn_State *L, const String *s, int argc, const Value *argv,
                 bool left, bool right, size_t *begin, size_t *end) {
    /* Cache all Latin-1 pages and the last wider page. Validate every
     * selector even when the receiver is empty. */
    uint64_t masks[5];
    uint32_t pages[5] = {0, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    if (argc && !rn_selector_page(L, argc, argv, 0, &masks[0])) return false;
    if (right) *end = 0;
    for (size_t i = 0; i < s->len;) {
        uint32_t cp = (unsigned char)s->data[i];
        size_t n = cp < 128 ? 1 : rn_u8_next(s->data + i, s->len - i, &cp);
        if (cp == UINT32_MAX)
            return rn_fail(L, RN_ARGUMENT, "invalid byte sequence in UTF-8");
        bool match;
        if (!argc) {
            match = cp == 0 || cp == ' ' || (cp >= '\t' && cp <= '\r');
        } else {
            uint32_t page = cp / 64;
            unsigned slot = page < 4 ? page : 4;
            if (pages[slot] != page) {
                if (!rn_selector_page(L, argc, argv, page * 64, &masks[slot])) return false;
                pages[slot] = page;
            }
            match = (masks[slot] & (UINT64_C(1) << (cp % 64))) != 0;
        }
        if (!match) {
            if (!right) break;
            *end = i + n;
        } else if (left && *begin == i) {
            *begin = i + n;
        }
        i += n;
    }
    if (*end < *begin) *end = *begin;
    return true;
}

static size_t chopped(const char *data, size_t n) {
    if (!n) return 0;
    if (n >= 2 && data[n - 1] == '\n' && data[n - 2] == '\r') return n - 2;
    size_t start = n - 1;
    while (start && n - start < 4 && ((unsigned char)data[start] & 0xc0) == 0x80)
        --start;
    return rn_u8_next(data + start, n - start, NULL) == n - start ? start : n - 1;
}

static size_t chomped(const char *data, size_t n, const String *sep) {
    if (!sep || (sep->len == 1 && sep->data[0] == '\n')) {
        if (n && data[n - 1] == '\n') --n;
        if (n && data[n - 1] == '\r') --n;
    } else if (!sep->len) {
        while (n && data[n - 1] == '\n') {
            --n;
            if (n && data[n - 1] == '\r') --n;
        }
    } else if (sep->len <= n && !memcmp(data + n - sep->len, sep->data, sep->len)) {
        n -= sep->len;
    }
    return n;
}

bool rn_str_strip(RN_METHOD_ARGS) {
    (void)block;
    if (recv.type != RN_STRING) return false;
    bool both = rn_name_is(name, "strip");
    bool left = both || rn_name_is(name, "lstrip");
    bool right = both || rn_name_is(name, "rstrip");
    bool chop = rn_name_is(name, "chop");
    bool chomp = rn_name_is(name, "chomp");
    bool prefix = rn_name_is(name, "delete_prefix");
    if (!left && !right && !chop && !chomp && !prefix && !rn_name_is(name, "delete_suffix"))
        return false;

    const String *arg = NULL;
    if (!left && !right && !chop && !chomp) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        arg = rn_str_as_string(L, argv[0]);
        if (!arg) return false;
    }
    const String *s = recv.as.str;
    size_t begin = 0, end = s->len;
    if (!rn_charge(L, s->len)) return false;
    if (left || right) {
        if (!trim(L, s, argc, argv, left, right, &begin, &end)) return false;
    } else if (chop) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "chop expects no arguments");
        end = chopped(s->data, end);
    } else {
        if (argc > 1 || (!chomp && argc != 1))
            return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
        if (chomp && argc && argv[0].type == RN_NIL) {
            *out = recv;
            return true;
        }
        if (chomp) {
            if (argc && argv[0].type != RN_STRING)
                return rn_fail(L, RN_TYPE, "expected a String");
            end = chomped(s->data, end, argc ? argv[0].as.str : NULL);
        } else if (arg->len <= end) {
            size_t pos = prefix ? 0 : end - arg->len;
            bool boundary = prefix ? rn_str_boundary(s, arg->len) || rn_str_valid(arg)
                                   : rn_str_valid(arg);
            if (boundary && !memcmp(s->data + pos, arg->data, arg->len)) {
                if (prefix) begin = arg->len;
                else end -= arg->len;
            }
        }
    }
    *out = !begin && end == s->len ? recv : rn_str(L, s->data + begin, end - begin);
    return out->type == RN_STRING;
}
