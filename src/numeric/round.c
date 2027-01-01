#include "num.h"
#include <stdio.h>
#include <stdlib.h>

typedef enum { NEAREST, DOWN, UP, TOWARD_ZERO } Direction;
typedef enum { HALF_UP, HALF_DOWN, HALF_EVEN } Half;

/* Integer rounding for negative precisions must not go through double.
 * Ruby's modulo gives the distance from the lower multiple for either sign. */
static bool round_integer(rn_State *L, Value x, int64_t places, Direction dir,
                          Half half, Value *out)
{
    int sign = num_cmp(x, rn_int(0));
    size_t bound = x.type == RN_BIGINT ? 10 * x.as.big->len : 19;
    if (!sign || ((uint64_t)places > bound &&
        !((dir == UP && sign > 0) || (dir == DOWN && sign < 0)))) {
        *out = rn_int(0);
        return true;
    }

    Value unit, rem;
    if (!rn_binary(L, OP_POW, rn_int(10), rn_int(places), &unit) ||
        !rn_binary(L, OP_MOD, x, unit, &rem)) return false;
    if (!num_cmp(rem, rn_int(0))) {
        *out = x;
        return true;
    }
    bool higher = dir == UP || (dir == TOWARD_ZERO && sign < 0);
    if (dir == NEAREST) {
        Value midpoint;
        if (!rn_binary(L, OP_DIV, unit, rn_int(2), &midpoint)) return false;
        int cmp = num_cmp(rem, midpoint);
        if (!cmp && half == HALF_EVEN) {
            Value q, parity;
            if (!rn_binary(L, OP_DIV, x, unit, &q) ||
                !rn_binary(L, OP_MOD, q, rn_int(2), &parity)) return false;
            higher = num_cmp(parity, rn_int(0)) != 0;
        } else {
            higher = cmp > 0 || (!cmp && (half == HALF_UP ? sign > 0 : sign < 0));
        }
    }
    if (higher) {
        Value diff;
        return rn_binary(L, OP_SUB, unit, rem, &diff) && rn_binary(L, OP_ADD, x, diff, out);
    }
    return rn_binary(L, OP_SUB, x, rem, out);
}

static double round_decimal(double x, int64_t digits, Direction dir, Half half)
{
    double scale = pow(10.0, (double)digits);
    if (fabs(x) >= 0x1p52 / scale) return x;
    double y = x * scale;
    if (dir == TOWARD_ZERO) dir = x < 0 ? UP : DOWN;
    if (dir == UP) y = ceil(y);
    else if (dir == DOWN) {
        y = floor(y);
        if ((y + 1) / scale <= x) ++y;
    } else {
        /* Compare the midpoint at the input's scale. For example, 1.005
         * scales to just below 100.5, but 100.5 / 100 equals the input. */
        double lo = floor(fabs(y));
        double mid = (lo + 0.5) / scale;
        bool tie_up = half == HALF_UP || (half == HALF_EVEN && fmod(lo, 2) != 0);
        y = copysign(lo + (fabs(x) > mid || (fabs(x) == mid && tie_up)), x);
    }
    return y / scale;
}

/* At 15 or more places Ruby rounds the exact input. The denominator of
 * any binary64 divides 2^1074, so 1074 decimal places suffice even for
 * subnormals. Counting back from the end avoids assuming a locale. */
static bool round_precise(rn_State *L, double x, int digits, Direction dir, Half half, Value *out)
{
    if (!rn_charge(L, 1074)) return false;
    char buf[1100];
    int n = snprintf(buf, sizeof buf, "%.1074f", fabs(x));
    if (n < 1075 || (size_t)n >= sizeof buf)
        return rn_fail(L, RN_RANGE, "cannot expand decimal");
    int start = n - 1074, cut = start + digits;
    bool tail = false;
    for (int i = cut + 1; i < n; i++) tail |= buf[i] != '0';
    bool up = dir == UP ? x > 0 : dir == DOWN && x < 0;
    if (dir == NEAREST) {
        bool tie_up = half == HALF_UP || (half == HALF_EVEN && (buf[cut - 1] - '0') % 2);
        up = buf[cut] > '5' || (buf[cut] == '5' && (tail || tie_up));
    }
    if (up && (buf[cut] != '0' || tail)) {
        int i = cut;
        while (i > start && buf[i - 1] == '9') buf[--i] = '0';
        if (i == start) {
            *out = rn_float(copysign(floor(fabs(x)) + 1, x));
            return true;
        }
        ++buf[i - 1];
    }
    buf[cut] = 0;
    *out = rn_float(copysign(strtod(buf, NULL), x));
    return true;
}

bool num_round_method(RN_METHOD_ARGS)
{
    (void)block;
    Direction dir;
    if (rn_name_is(name, "round")) dir = NEAREST;
    else if (rn_name_is(name, "floor")) dir = DOWN;
    else if (rn_name_is(name, "ceil")) dir = UP;
    else if (rn_name_is(name, "truncate")) dir = TOWARD_ZERO;
    else return false;

    Half half = HALF_UP;
    if (dir == NEAREST && argc >= 1 && argv[argc - 1].type == RN_HASH) {
        Hash *kwargs = argv[--argc].as.hash;
        if (kwargs->len) {
            Entry option = kwargs->entries[0];
            if (kwargs->len != 1 || option.key.type != RN_SYMBOL ||
                !rn_name_is(option.key.as.str, "half"))
                return rn_fail(L, RN_ARGUMENT, "unknown rounding keyword");
            Value mode = option.value;
            if (mode.type != RN_NIL) {
                if (!rn_isstr(mode) || mode.as.str->len > 4)
                    return rn_fail(L, RN_ARGUMENT, "invalid rounding mode");
                char s[5] = {0};
                for (size_t i = 0; i < mode.as.str->len; ++i) {
                    char c = mode.as.str->data[i];
                    s[i] = c >= 'A' && c <= 'Z' ? (char)(c + ('a' - 'A')) : c;
                }
                if (memcmp(s, "even", 4) == 0) half = HALF_EVEN;
                else if (memcmp(s, "down", 4) == 0) half = HALF_DOWN;
                else if (mode.as.str->len != 2 || memcmp(s, "up", 2))
                    return rn_fail(L, RN_ARGUMENT, "invalid rounding mode");
            }
        }
    }
    if (argc > 1) return rn_fail(L, RN_ARGUMENT, "expected zero or one precision argument");
    Value precision = argc ? argv[0] : rn_int(0);
    if (precision.type == RN_FLOAT && !num_double_int(L, precision.as.f, &precision)) return false;
    if (!num_is_int(precision)) return rn_fail(L, RN_TYPE, "precision must be an integer");
    if (precision.type == RN_BIGINT || precision.as.i < INT32_MIN || precision.as.i > INT32_MAX)
        return rn_fail(L, RN_RANGE, "precision out of range");
    int64_t digits = precision.as.i;
    if (recv.type == RN_FLOAT) {
        double x = recv.as.f;
        if (digits > 0) {
            if (!isfinite(x) || x == 0 || digits > 324 || (digits >= 15 && fabs(x) >= 32)) {
                *out = recv;
                return true;
            }
            if (digits >= 15) return round_precise(L, x, (int)digits, dir, half, out);
            *out = rn_float(round_decimal(x, digits, dir, half));
            return true;
        }
        if (!digits) return num_double_int(L, round_decimal(x, 0, dir, half), out);
        if (dir == DOWN) x = floor(x);
        if (dir == UP) x = ceil(x);
        if (!num_double_int(L, x, &recv)) return false;
    }
    if (digits < 0) return round_integer(L, recv, -digits, dir, half, out);
    *out = recv;
    return true;
}
