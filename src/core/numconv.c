#include "core.h"
#include "numeric/num.h"
#include "object/object.h"
#include "string/str.h"

static bool space(char c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

static bool numconv_floating(rn_State *L, const char *s, size_t len, bool trailing, Value *out)
{
    size_t i = len && (s[0] == '-' || s[0] == '+');
    bool hex = len - i >= 2 && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X');
    int base = hex ? 16 : 10;
    if (hex) i += 2;
    /* Ruby's all-zero hexadecimal integer form must end at the last
     * digit, including when followed by a binary exponent. */
    bool hex_zero = false;
    if (hex) {
        size_t j = i;
        while (j < len && s[j] == '0') ++j;
        if (j < len && s[j] == '_')
            return rn_fail(L, RN_ARGUMENT, "invalid value for Float()");
        hex_zero = j > i && (j == len || s[j] == 'p' || s[j] == 'P');
    }
    size_t whole = rn_str_scan_digits(s + i, len - i, base), fraction = 0;
    i += whole;
    bool point = i < len && s[i] == '.';
    if (point) {
        ++i;
        fraction = rn_str_scan_digits(s + i, len - i, base);
        i += fraction;
    }
    if (i < len && (hex ? s[i] == 'p' || s[i] == 'P' : s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < len && (s[i] == '-' || s[i] == '+')) ++i;
        size_t exp_digits = rn_str_scan_digits(s + i, len - i, 10);
        if (!exp_digits || (hex_zero && memchr(s + i, '_', exp_digits)))
            return rn_fail(L, RN_ARGUMENT, "invalid exponent for Float()");
        i += exp_digits;
    }
    if ((!whole && !fraction && !(hex && point)) || i != len || (hex_zero && trailing))
        return rn_fail(L, RN_ARGUMENT, "invalid value for Float()");
    if (!whole && !fraction) *out = rn_float(s[0] == '-' ? -0.0 : 0.0);
    else *out = rn_float(rn_str_float_parse(s, len, true));
    return true;
}

static bool numconv_integer(rn_State *L, const char *s, size_t len, int base, bool *raise, Value *out)
{
    size_t sign = len && (s[0] == '-' || s[0] == '+');
    int prefix = len - sign >= 2 && s[sign] == '0' ? rn_str_prefix(s[sign + 1]) : 0;
    /* A negative radix provides a fallback only when no prefix exists. */
    if (base <= 0) {
        if (prefix) base = prefix;
        else if (len - sign >= 2 && s[sign] == '0') base = 8;
        else if (base >= -36) base = base < -1 ? -base : 10;
    }
    if (base < 2 || base > 36) {
        *raise = true;
        return rn_fail(L, RN_ARGUMENT, "invalid radix %d", base);
    }
    size_t start = sign + (base == prefix ? 2u : 0u);
    if (start == len || rn_str_scan_digits(s + start, len - start, base) != len - start)
        return rn_fail(L, RN_ARGUMENT, "invalid value for Integer()");
    if (start == sign) return rn_parse_integer(L, s, len, base, out);
    if (!rn_parse_integer(L, s + start, len - start, base, out)) return false;
    return s[0] != '-' || rn_unary(L, OP_NEG, *out, out);
}

/* Only ordinary Ruby conversion failures can be swallowed by exception: false
 * or the fallback from to_int to to_i. Resource limits always propagate. */
static bool recoverable(const rn_State *L)
{
    if (L->unwind_target.type != RN_NIL) return false;
    switch (L->status) {
    case RN_RUNTIME: case RN_TYPE: case RN_ARGUMENT: case RN_NAME:
    case RN_RANGE: case RN_ZERO_DIVISION: case RN_KEY: case RN_INDEX:
        return true;
    default:
        return false;
    }
}

static bool object_number(rn_State *L, Value v, bool as_int, Value *out)
{
    static const char *const hooks[] = {"to_int", "to_i", "to_f"};
    for (int i = as_int ? 0 : 2; i < (as_int ? 2 : 3); ++i) {
        String *name = rn_string(L, hooks[i], strlen(hooks[i]));
        if (!name) return false;
        Class *owner;
        Value method;
        if (!obj_lookup(L, v, name, &owner, &method)) {
            if (L->status != RN_OK) return false;
            continue;
        }
        if (!obj_invoke(L, v, owner, method, 0, NULL, rn_nil(), out)) {
            if (i || !recoverable(L)) return false;
            rn_clearerror(L);
        } else if (as_int ? num_is_int(*out) : out->type == RN_FLOAT) return true;
    }
    return rn_fail(L, RN_TYPE, "cannot convert value into %s", as_int ? "Integer" : "Float");
}

static bool convert(rn_State *L, Value v, bool as_int, int base, bool *raise, Value *out)
{
    if (v.type == RN_STRING) {
        const char *s = v.as.str->data;
        size_t len = v.as.str->len;
        if (!rn_charge(L, len)) return false;
        while (len && space(*s)) { ++s; --len; }
        bool trailing = len && space(s[len - 1]);
        while (len && space(s[len - 1])) --len;
        return as_int ? numconv_integer(L, s, len, base, raise, out) : numconv_floating(L, s, len, trailing, out);
    }
    if (base) return rn_fail(L, RN_ARGUMENT, "base specified for non string value");
    if (!rn_isnum(v)) return object_number(L, v, as_int, out);
    if (as_int && v.type == RN_FLOAT) return num_double_int(L, v.as.f, out);
    *out = as_int ? v : rn_float(num_double(v));
    return true;
}

bool rn_core_numconv(RN_METHOD_ARGS)
{
    (void)recv;
    (void)block;
    bool as_int = rn_name_is(name, "Integer");
    if (!as_int && !rn_name_is(name, "Float")) return false;
    bool raise = true;
    if (argc > 1 && argv[argc - 1].type == RN_HASH) {
        Hash *opts = argv[--argc].as.hash;
        if (opts->len != 1 || opts->entries[0].key.type != RN_SYMBOL ||
            !rn_name_is(opts->entries[0].key.as.str, "exception") ||
            opts->entries[0].value.type != RN_BOOL)
            return rn_fail(L, RN_ARGUMENT, "expected exception: true or false");
        raise = opts->entries[0].value.as.boolean;
    }
    if (argc < 1 || argc > (as_int ? 2 : 1))
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments for numeric conversion");
    int base = 0;
    if (argc == 2) {
        Value b = argv[1];
        if (b.type == RN_INTEGER && b.as.i >= INT_MIN && b.as.i <= INT_MAX)
            base = (int)b.as.i;
        else if (b.type == RN_FLOAT && b.as.f > (double)INT_MIN - 1.0 &&
                 b.as.f < (double)INT_MAX + 1.0)
            base = (int)b.as.f;
        else if (rn_isnum(b)) return rn_fail(L, RN_RANGE, "radix out of range");
        else return rn_fail(L, RN_TYPE, "expected integer radix");
    }
    if (convert(L, argv[0], as_int, base, &raise, out)) return true;
    if (raise || !recoverable(L)) return false;
    rn_clearerror(L);
    *out = rn_nil();
    return true;
}
