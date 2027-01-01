#include "str.h"
#include <stdio.h>
#include <stdlib.h>

static int digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 36;
}

/* Ruby accepts separators only between two digits. Keep the actual digit
 * span intact so the numeric parser can handle overflow and big integers. */
size_t rn_str_scan_digits(const char *s, size_t len, int base) {
    size_t i = 0;
    while (i < len && digit(s[i]) < base) {
        ++i;
        if (len - i >= 2 && s[i] == '_' && digit(s[i + 1]) < base) ++i;
    }
    return i;
}

int rn_str_prefix(char c) {
    switch (c) {
    case 'b': case 'B': return 2;
    case 'o': case 'O': return 8;
    case 'd': case 'D': return 10;
    case 'x': case 'X': return 16;
    default: return 0;
    }
}

static bool convert_integer(rn_State *L, const char *s, size_t len, int base, bool oct, Value *out) {
    size_t sign = len && (s[0] == '+' || s[0] == '-');
    int pre = len - sign >= 2 && s[sign] == '0' ? rn_str_prefix(s[sign + 1]) : 0;
    /* Unlike to_i(8), oct recognizes all four explicit radix prefixes. */
    if (pre && (oct || !base)) base = pre;
    if (!base) base = sign < len && s[sign] == '0' ? 8 : 10;
    size_t start = sign + (pre == base ? 2u : 0u);
    size_t n = rn_str_scan_digits(s + start, len - start, base);
    if (!n) {
        *out = rn_int(0);
        return true;
    }
    if (start == sign) return rn_parse_integer(L, s, n + sign, base, out);
    if (!rn_parse_integer(L, s + start, n, base, out)) return false;
    return s[0] != '-' || rn_unary(L, OP_NEG, *out, out);
}

/* Normalize to an integer significand plus exponent. No locale-dependent
 * decimal point is passed to strtod. Every binary64 rounding boundary has
 * fewer than 800 significant decimal digits, so one sticky digit suffices
 * beyond that bound. This also bounds libc work on very long inputs. */
double rn_str_float_parse(const char *s, size_t len, bool strict_hex) {
    bool neg = len && s[0] == '-';
    size_t i = neg || (len && s[0] == '+');
    bool hex = (strict_hex || i) && len - i >= 2 && s[i] == '0' && rn_str_prefix(s[i + 1]) == 16;
    int base = hex ? 16 : 10;
    size_t start = i + (hex ? 2u : 0u);
    size_t end = start + rn_str_scan_digits(s + start, len - start, base);
    size_t dot = end;
    if (end < len && s[end] == '.') {
        ++end;
        end += rn_str_scan_digits(s + end, len - end, base);
    }
    char buf[832];
    size_t n = 0, kept = 0;
    int64_t scale = 0, exp = 0;
    bool sticky = false, any = false;
    if (hex) { buf[n++] = '0'; buf[n++] = 'x'; }
    for (i = start; i < end; ++i) {
        if (s[i] == '.' || s[i] == '_') continue;
        any = true;
        if (i > dot) --scale;
        if (!kept && s[i] == '0') continue;
        if (kept < 800) {
            buf[n++] = s[i];
            ++kept;
        } else {
            ++scale;
            if (s[i] != '0') sticky = true;
        }
    }
    if (!kept) return any && neg ? -0.0 : 0.0;
    if (sticky) { buf[n++] = '1'; --scale; }
    char marker = hex ? 'p' : 'e';
    if (end < len && (s[end] == marker || s[end] == (hex ? 'P' : 'E'))) {
        i = end + 1;
        bool negative = i < len && s[i] == '-';
        if (negative || (i < len && s[i] == '+')) ++i;
        size_t stop = i + rn_str_scan_digits(s + i, len - i, 10);
        /* Objects have at most UINT32_MAX bytes, so a larger exponent
         * cannot cancel the scale, even for hexadecimal notation. */
        for (; i < stop && exp < INT64_C(100000000000); ++i)
            if (s[i] != '_') exp = exp * 10 + (s[i] - '0');
        if (negative) exp = -exp;
    }
    exp += scale * (hex ? 4 : 1);
    int power = exp > 10000 ? 10000 : exp < -10000 ? -10000 : (int)exp;
    int wrote = snprintf(buf + n, sizeof buf - n, "%c%d", marker, power);
    if (wrote < 0 || (size_t)wrote >= sizeof buf - n) return 0.0;
    double result = strtod(buf, NULL);
    return neg ? -result : result;
}

bool rn_str_convert(RN_METHOD_ARGS) {
    (void)block;
    if (recv.type != RN_STRING) return false;
    bool to_i = rn_name_is(name, "to_i"), to_f = rn_name_is(name, "to_f");
    bool oct = rn_name_is(name, "oct"), hex = rn_name_is(name, "hex");
    if (!to_i && !to_f && !oct && !hex) return false;
    if (argc < 0 || argc > (to_i ? 1 : 0))
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments for numeric conversion");
    int base = oct ? 8 : hex ? 16 : 10;
    if (argc) {
        Value v = argv[0];
        if (v.type == RN_INTEGER && v.as.i >= INT_MIN && v.as.i <= INT_MAX)
            base = (int)v.as.i;
        else if (v.type == RN_FLOAT && v.as.f > (double)INT_MIN - 1.0 &&
                 v.as.f < (double)INT_MAX + 1.0)
            base = (int)v.as.f;
        else if (rn_isnum(v)) return rn_fail(L, RN_RANGE, "radix out of range");
        else return rn_fail(L, RN_TYPE, "expected integer radix");
        if (base < 0 || base == 1 || base > 36)
            return rn_fail(L, RN_ARGUMENT, "invalid radix %d", base);
    }
    size_t len = recv.as.str->len;
    const char *s = recv.as.str->data;
    if (!rn_charge(L, len)) return false;
    while (len && (*s == ' ' || (*s >= '\t' && *s <= '\r'))) { ++s; --len; }
    if (!to_f) return convert_integer(L, s, len, base, oct, out);
    *out = rn_float(rn_str_float_parse(s, len, false));
    return true;
}
