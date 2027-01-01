#include "str.h"

/* A literal pattern has a full match but no capture groups. */
static bool expand(rn_State *L, StrBuf *buf, const String *replacement,
                   const String *s, size_t begin, size_t end) {
    const char *data = replacement->data;
    size_t n = replacement->len, start = 0;
    if (!rn_charge(L, n)) return false;
    for (size_t i = 0; i + 1 < n; ++i) {
        if (data[i] != '\\') continue;
        if (!sb_add(L, buf, data + start, i - start)) return false;
        char code = data[++i];
        const char *part = s->data;
        size_t len = 0;
        if (code == '&' || code == '0') {
            part += begin;
            len = end - begin;
        } else if (code == '`') {
            len = begin;
        } else if (code == '\'') {
            part += end;
            len = s->len - end;
        } else if (code == '\\') {
            part = data + i;
            len = 1;
        } else if (code == 'k' && i + 1 < n && data[i + 1] == '<') {
            return rn_fail(L, RN_ARGUMENT, "undefined group name reference");
        } else if (code != '+' && (code < '1' || code > '9')) {
            part = data + i - 1;
            len = 2;
        }
        if (!sb_add(L, buf, part, len)) return false;
        start = i + 1;
    }
    return sb_add(L, buf, data + start, n - start);
}

static bool substitute(rn_State *L, Value recv, bool all, int argc,
                       const Value *argv, Value block, Value *out) {
    if (argc != 2 && !(argc == 1 && block.type == RN_PROC))
        return rn_fail(L, RN_ARGUMENT, "expected pattern and replacement or block");
    if (argv[0].type != RN_STRING)
        return rn_fail(L, RN_TYPE, "expected a String pattern");
    const String *s = recv.as.str, *pat = argv[0].as.str;
    const String *replacement = NULL;
    bool escapes = false;
    if (argc == 2) {
        if (argv[1].type == RN_STRING) {
            replacement = argv[1].as.str;
            if (!rn_charge(L, replacement->len)) return false;
            escapes = memchr(replacement->data, '\\', replacement->len) != NULL;
        } else if (argv[1].type != RN_HASH) {
            return rn_fail(L, RN_TYPE, "expected a String or Hash replacement");
        }
    }
    StrBuf buf = {0};
    size_t copied = 0, search = 0;
    bool matched = false;
    for (;;) {
        if (!rn_charge(L, 1)) goto fail;
        const char *hit = pat->len
            ? rn_str_find(L, s->data + search, s->len - search, pat->data, pat->len)
            : s->data + search;
        if (!hit) {
            if (L->status != RN_OK) goto fail;
            break;
        }
        size_t begin = (size_t)(hit - s->data);
        if (!sb_add(L, &buf, s->data + copied, begin - copied)) goto fail;
        size_t match_len = pat->len;
        copied = begin + match_len;
        matched = true;
        if (argc == 1) {
            /* With a literal pattern Ruby yields the pattern itself.
             * The callback can mutate it, so read its bytes anew on
             * the next pass. Only the receiver's bytes stay borrowed. */
            Value value;
            if (!rn_call_proc(L, block, 1, argv, &value)) goto fail;
            replacement = rn_format(L, value, false);
            if (!replacement) goto fail;
        } else if (!replacement) {
            replacement = rn_format(L, rn_hash_get(argv[1].as.hash, argv[0]), false);
            if (!replacement) goto fail;
        }
        if (escapes) {
            if (!expand(L, &buf, replacement, s, begin, copied)) goto fail;
        } else if (!sb_add(L, &buf, replacement->data, replacement->len)) {
            goto fail;
        }
        if (!all || (copied == s->len && (!match_len || pat->len))) break;
        search = copied;
        /* Empty matches occur once at each character boundary, including
         * the end. Keep the skipped character for the next literal span. */
        if (!match_len) search += rn_u8_next(s->data + search, s->len - search, NULL);
    }
    if (!matched) {
        *out = recv;
        return true;
    }
    if (!sb_add(L, &buf, s->data + copied, s->len - copied)) goto fail;
    return sb_finish(L, &buf, out);
fail:
    sb_free(L, &buf);
    return false;
}

/* Read one selector range without materializing its expansion. */
static bool tr_range(rn_State *L, const String *s, size_t *pos, uint32_t *lo, uint32_t *hi) {
    size_t i = *pos;
    if (s->data[i] == '\\' && s->len - i > 1) ++i;
    i += rn_u8_next(s->data + i, s->len - i, lo);
    *hi = *lo;
    if (s->len - i > 1 && s->data[i] == '-') {
        ++i;
        i += rn_u8_next(s->data + i, s->len - i, hi);
    }
    if (*lo == UINT32_MAX || *hi == UINT32_MAX)
        return rn_fail(L, RN_ARGUMENT, "invalid byte sequence in UTF-8");
    if (*lo > *hi)
        return rn_fail(L, RN_ARGUMENT, "invalid range in string transliteration");
    *pos = i;
    return true;
}

/* Match a page of 64 input characters in one pass over the selector,
 * irrespective of the total number of characters represented by ranges.
 * Later occurrences of a character override earlier ones. */
static bool tr_page(rn_State *L, const String *from, const String *to, uint32_t base,
                    uint32_t map[64], bool *byte_complement) {
    if (!rn_charge(L, (uint64_t)from->len + to->len + 64)) return false;
    bool negate = from->len > 1 && from->data[0] == '^';
    *byte_complement = negate;
    size_t i = negate ? 1 : 0, j = 0;
    uint32_t next = 1, last = 0;
    if (negate) {
        while (j < to->len) {
            if (!tr_range(L, to, &j, &next, &last)) return false;
        }
    }
    for (size_t k = 0; k < 64; ++k) map[k] = negate ? last : UINT32_MAX;
    while (i < from->len) {
        uint32_t lo, hi;
        if (!tr_range(L, from, &i, &lo, &hi)) return false;
        if (hi > 255) *byte_complement = false;
        while (lo <= hi) {
            if (next > last && j < to->len && !tr_range(L, to, &j, &next, &last))
                return false;
            bool repeat = negate || next > last;
            uint32_t end = hi;
            if (!repeat && hi - lo > last - next) end = lo + (last - next);
            uint32_t a = lo < base ? base : lo;
            uint32_t b = end > base + 63 ? base + 63 : end;
            if (a <= b) {
                if (!rn_charge(L, b - a + 1)) return false;
                for (uint32_t cp = a; cp <= b; ++cp) {
                    map[cp - base] = negate ? UINT32_MAX : repeat ? last : next + (cp - lo);
                }
            }
            if (!repeat) next += end - lo + 1;
            lo = end + 1;
        }
    }
    return true;
}

bool rn_str_replace(RN_METHOD_ARGS) {
    if (recv.type != RN_STRING) return false;
    bool all = rn_name_is(name, "gsub");
    if (all || rn_name_is(name, "sub"))
        return substitute(L, recv, all, argc, argv, block, out);

    bool tr_s = rn_name_is(name, "tr_s");
    bool tr = tr_s || rn_name_is(name, "tr");
    bool squeeze = rn_name_is(name, "squeeze");
    bool count = rn_name_is(name, "count");
    if (!tr && !squeeze && !count && !rn_name_is(name, "delete")) return false;
    if (tr ? argc != 2 : !squeeze && !argc)
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
    for (int k = 0; k < argc; ++k) {
        if (argv[k].type != RN_STRING)
            return rn_fail(L, RN_TYPE, "expected a String selector");
    }
    if (tr && !argv[1].as.str->len) {
        tr = false;
        argc = 1;
    }
    const String *s = recv.as.str;
    if (!rn_charge(L, s->len)) return false;
    /* count and squeeze validate their selectors even on empty input. */
    if (!s->len && (count || squeeze)) {
        uint64_t ignored;
        if (!rn_selector_page(L, argc, argv, 0, &ignored)) return false;
    }
    StrBuf buf = {0};
    size_t start = 0;
    int64_t hits = 0;
    uint32_t previous = UINT32_MAX;
    /* Keep both ASCII pages resident and one page for wider characters. */
    uint32_t pages[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
    uint32_t map[3][64];
    uint64_t masks[3] = {0};
    bool byte_complement = false, ascii = true;
    if (tr && !tr_s && argv[0].as.str->len > 1 && argv[0].as.str->data[0] == '^') {
        for (size_t i = 0; i < s->len && ascii; ++i)
            ascii = (unsigned char)s->data[i] < 128;
    }
    for (size_t i = 0; i < s->len;) {
        uint32_t cp;
        size_t n = rn_u8_next(s->data + i, s->len - i, &cp);
        if (cp == UINT32_MAX) {
            rn_fail(L, RN_ARGUMENT, "invalid byte sequence in UTF-8");
            goto fail;
        }
        uint32_t page = cp / 64, slot = page < 2 ? page : 2;
        if (pages[slot] != page) {
            if (tr) {
                if (!tr_page(L, argv[0].as.str, argv[1].as.str, page * 64,
                             map[slot], &byte_complement)) goto fail;
            } else if (!rn_selector_page(L, argc, argv, page * 64, &masks[slot])) goto fail;
            pages[slot] = page;
        }
        bool selected = tr ? map[slot][cp % 64] != UINT32_MAX
                           : (masks[slot] & (UINT64_C(1) << (cp % 64))) != 0;
        /* Ruby 4 uses a byte table for complemented selectors whose
         * exclusions all fit in one byte. tr_s skips wider input there,
         * while tr on ASCII input writes the replacement's low byte. */
        if (byte_complement && tr_s && cp > 255) selected = false;
        if (selected && count) {
            ++hits;
        } else if (selected && (!squeeze || previous == cp)) {
            if (!sb_add(L, &buf, s->data + start, i - start)) goto fail;
            start = i + n;
            if (tr) {
                cp = map[slot][cp % 64];
                if (!tr_s || cp != previous) {
                    char bytes[4];
                    size_t len;
                    if (byte_complement && !tr_s && ascii) {
                        bytes[0] = (char)(unsigned char)cp;
                        len = 1;
                    } else {
                        len = rn_u8_encode(cp, bytes);
                    }
                    if (!len) {
                        rn_fail(L, RN_ARGUMENT, "invalid character in transliteration");
                        goto fail;
                    }
                    if (!sb_add(L, &buf, bytes, len)) goto fail;
                }
            }
        }
        previous = selected ? cp : UINT32_MAX;
        i += n;
    }
    if (!start) {
        *out = count ? rn_int(hits) : recv;
        return true;
    }
    if (!sb_add(L, &buf, s->data + start, s->len - start)) goto fail;
    return sb_finish(L, &buf, out);
fail:
    sb_free(L, &buf);
    return false;
}
