#include "str.h"

bool rn_str_valid(const String *s) {
    if (s->chars == UINT16_MAX) return true;
    for (size_t i = rn_u8_ascii_prefix(s->data, s->len); i < s->len;) {
        if ((unsigned char)s->data[i] < 128) { ++i; continue; }
        uint32_t cp;
        i += rn_u8_next(s->data + i, s->len - i, &cp);
        if (cp == UINT32_MAX) return false;
    }
    return true;
}

/* Iterators hold byte spans across Ruby calls. Prevent replacement of both
 * the receiver and the delimiter while those spans are in use. */
static bool iterate(bool (*fn)(RN_METHOD_ARGS), RN_METHOD_ARGS) {
    String *s = recv.as.str;
    String *sep = fn != rn_str_replace && argc && argv[0].type == RN_STRING ? argv[0].as.str : NULL;
    if (block.type == RN_NIL) return fn(L, recv, name, argc, argv, block, out);
    ++s->locks;
    if (sep) ++sep->locks;
    bool ok = fn(L, recv, name, argc, argv, block, out);
    if (sep) --sep->locks;
    --s->locks;
    return ok;
}

static bool edit_copy(RN_METHOD_ARGS) {
    if (L->status != RN_OK || recv.type != RN_STRING) return false;
    if (rn_str_strip(L, recv, name, argc, argv, block, out)) return true;
    if (L->status != RN_OK) return false;
    return iterate(rn_str_replace, L, recv, name, argc, argv, block, out);
}

/* Strip and substitution helpers return the input on a miss. Bang methods
 * use this signal, while ordinary methods return an independent String. */
bool rn_str_transform(RN_METHOD_ARGS) {
    return rn_str_case(L, recv, name, argc, argv, block, out) ||
           edit_copy(L, recv, name, argc, argv, block, out);
}

static bool string_copy(rn_State *L, const String *s, bool frozen, Value *out) {
    if (!rn_charge(L, s->len)) return false;
    *out = rn_str(L, s->data, s->len);
    if (out->type != RN_STRING) return false;
    out->as.str->frozen = frozen;
    return true;
}

bool rn_string_method(RN_METHOD_ARGS) {
    if (!rn_isstr(recv)) return false;
    String *s = recv.as.str;
    bool symbol = recv.type == RN_SYMBOL;
    /* The longest name in rn_str_ops is "eql?". Case methods start at
     * six bytes ("upcase"). Skip unrelated groups in the common paths. */
    if (name->len <= 4) {
        if (rn_str_ops(L, recv, name, argc, argv, block, out)) return true;
        if (L->status != RN_OK) return false;
    }
    if (rn_name_is(name, "length") || rn_name_is(name, "size")) {
        if (!rn_charge(L, s->len)) return false;
        *out = rn_int((int64_t)rn_str_length(s));
    } else if (name->len >= 6 && rn_str_case(L, recv, name, argc, argv, block, out)) {
        return true;
    } else if (L->status != RN_OK) {
        return false;
    } else if (rn_name_is(name, "empty?")) *out = rn_bool(!s->len);
    else if (!symbol && rn_name_is(name, "bytesize")) *out = rn_int((int64_t)s->len);
    else if (!symbol && rn_name_is(name, "sum")) {
        if (argc > 1) return rn_fail(L, RN_ARGUMENT, "sum expects at most one width");
        int64_t bits = 16;
        if (argc && !rn_str_as_long(L, argv[0], &bits)) return false;
        if (bits < INT32_MIN || bits > INT32_MAX)
            return rn_fail(L, RN_RANGE, "checksum width outside int range");
        if (!rn_charge(L, s->len)) return false;
        /* Objects use 32-bit byte sizes. The full sum fits in 40 bits. */
        uint64_t total = 0;
        for (size_t i = 0; i < s->len; ++i) total += (unsigned char)s->data[i];
        if (bits > 0 && bits < 40) total &= (UINT64_C(1) << bits) - 1;
        *out = rn_int((int64_t)total);
        return true;
    } else if (rn_name_is(name, "freeze")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "freeze expects no arguments");
        if (!symbol) s->frozen = true;
        *out = recv;
    } else if (rn_name_is(name, "frozen?")) *out = rn_bool(symbol || s->frozen);
    else if (rn_name_is(name, "to_s") || (!symbol && rn_name_is(name, "to_str")) ||
             (symbol && (rn_name_is(name, "name") || rn_name_is(name, "id2name")))) {
        if (!symbol) *out = recv;
        else if (!string_copy(L, s, rn_name_is(name, "name"), out)) return false;
    } else if (rn_name_is(name, "to_sym") || rn_name_is(name, "intern")) {
        if (symbol) *out = recv;
        else {
            if (!rn_charge(L, s->len)) return false;
            if (!rn_str_valid(s)) return rn_fail(L, RN_ARGUMENT, "invalid byte sequence in UTF-8");
            *out = rn_symbol(L, s->data, s->len);
            if (out->type != RN_SYMBOL) return false;
            out->as.str->frozen = true;
        }
    } else if (rn_name_is(name, "succ") || rn_name_is(name, "next")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        String *next = rn_str_successor(L, s);
        if (!next) return false;
        next->frozen = symbol;
        *out = rn_obj(recv.type, next);
    } else if (rn_name_is(name, "inspect")) {
        *out = rn_obj(RN_STRING, rn_format(L, recv, true));
    } else if (!symbol && rn_name_is(name, "ord")) {
        uint32_t cp;
        if (!rn_u8_next(s->data, s->len, &cp) || cp == UINT32_MAX)
            return rn_fail(L, RN_ARGUMENT, "expected a valid nonempty string");
        *out = rn_int(cp);
    } else if (!symbol && (rn_name_is(name, "ascii_only?") || rn_name_is(name, "valid_encoding?"))) {
        if (!rn_charge(L, s->len)) return false;
        *out = rn_bool(name->data[0] == 'a' ? rn_str_ascii(s) : rn_str_valid(s));
    } else if (rn_name_is(name, "dup") || rn_name_is(name, "clone")) {
        if (symbol) *out = recv;
        else if (!string_copy(L, s, s->frozen && rn_name_is(name, "clone"), out)) return false;
    } else if (!symbol && (rn_name_is(name, "+@") || rn_name_is(name, "-@"))) {
        bool frozen = name->data[0] == '-';
        if (s->frozen == frozen) *out = recv;
        else if (!string_copy(L, s, frozen, out)) return false;
    } else {
#define TRY_PART(fn) do { \
            if (fn(L, recv, name, argc, argv, block, out)) return true; \
            if (L->status != RN_OK) return false; \
        } while (0)
        TRY_PART(rn_str_slice);
        if (!symbol) TRY_PART(rn_str_mutate);
        if (edit_copy(L, recv, name, argc, argv, block, out)) {
            if (!symbol && out->type == RN_STRING && out->as.str == s)
                return string_copy(L, s, false, out);
            return true;
        }
        if (L->status != RN_OK) return false;
        TRY_PART(rn_str_search);
        if (symbol) return false;
        TRY_PART(rn_str_convert);
#undef TRY_PART
        if (rn_name_is(name, "%")) return rn_str_percent(L, recv, name, argc, argv, block, out);
        if (rn_name_is(name, "upto")) return rn_str_upto(L, recv, name, argc, argv, block, out);
        if (rn_name_is(name, "split")) return iterate(rn_str_split, L, recv, name, argc, argv, block, out);
        return iterate(rn_str_iter, L, recv, name, argc, argv, block, out);
    }
    if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
    return L->status == RN_OK;
}
