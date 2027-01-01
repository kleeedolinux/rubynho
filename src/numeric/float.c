#include "num.h"
#include <float.h>
#include <math.h>

_Static_assert(FLT_RADIX == 2 && DBL_MANT_DIG == 53 && DBL_MAX_EXP == 1024,
               "Rubynho requires binary64 doubles");

/* Keep the exact high significand, guard and sticky bits. Accumulating
 * rounded limb products in double can round twice at a tie. */
static double words_double(const uint32_t *p, size_t len)
{
    if (!len) return 0;
    if (len > DBL_MAX_EXP / 32) return INFINITY;
    if (len <= 2) {
        uint64_t n = p[0];
        if (len == 2) n |= (uint64_t)p[1] << 32;
        return (double)n;
    }

    unsigned bits = (unsigned)(len - 1) * 32;
    for (uint32_t high = p[len - 1]; high; high >>= 1) ++bits;
    unsigned shift = bits - DBL_MANT_DIG;
    uint64_t sig = 0;
    for (unsigned i = bits; i > shift;) {
        --i;
        sig = (sig << 1) | ((p[i / 32] >> (i % 32)) & 1u);
    }
    unsigned guard = shift - 1;
    size_t word = guard / 32;
    uint32_t mask = UINT32_C(1) << (guard % 32);
    if (p[word] & mask) {
        uint32_t sticky = p[word] & (mask - 1);
        for (size_t i = 0; i < word; ++i) sticky |= p[i];
        if (sticky || (sig & 1)) ++sig;
    }
    return ldexp((double)sig, (int)shift);
}

/* Convert a finite positive integral double to little-endian base 2^32. */
static void double_words(double x, uint32_t *p, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        double hi = floor(x * 0x1p-32);
        p[i] = (uint32_t)(x - hi * 0x1p32);
        x = hi;
    }
}

/* Compare an int64_t directly with a non-NaN double. The cast is only
 * defined for values whose truncated integer part is representable. */
static int small_cmp(int64_t n, double f)
{
    if (f >= 0x1p63) return -1;
    if (f < -0x1p63) return 1;
    int64_t trunc_f = (int64_t)f;
    if (n != trunc_f) return n > trunc_f ? 1 : -1;
    return ((double)n > f) - ((double)n < f);
}

bool num_float_ops(rn_State *L, Op op, Value a, Value b, Value *out)
{
    double x = num_double(a), y = num_double(b), z;
    switch (op) {
    case OP_ADD: z = x + y; break;
    case OP_SUB: z = x - y; break;
    case OP_MUL: z = x * y; break;
    case OP_DIV:
        if (y != 0) z = x / y;
        else if (x == 0 || isnan(x)) z = NAN;
        else z = !!signbit(x) != !!signbit(y) ? -INFINITY : INFINITY;
        break;
    case OP_MOD:
        if (y == 0) return rn_fail(L, RN_ZERO_DIVISION, "divided by 0");
        z = fmod(x, y);
        if ((z < 0 && y > 0) || (z > 0 && y < 0)) z += y;
        break;
    case OP_POW:
        if (x < 0 && isfinite(y) && trunc(y) != y)
            return rn_fail(L, RN_RANGE, "complex exponentiation is unsupported");
        z = pow(x, y);
        break;
    default: return rn_fail(L, RN_TYPE, "invalid operator for Float");
    }
    *out = rn_float(z);
    return true;
}

double rn_big_double(const BigInt *n)
{
    double x = words_double(n->limbs, n->len);
    return n->neg ? -x : x;
}

bool num_double_int(rn_State *L, double x, Value *out)
{
    if (!isfinite(x))
        return rn_fail(L, RN_RANGE, "cannot convert non-finite Float to Integer");
    if (x >= -0x1p63 && x < 0x1p63) {
        *out = rn_int((int64_t)x);
        return true;
    }
    /* Every representable value this large is already integral. */
    size_t len = (size_t)ilogb(fabs(x)) / 32 + 1;
    BigInt *n = num_alloc(L, len);
    if (!n) return false;
    double_words(fabs(x), n->limbs, len);
    *out = num_finish(n, len, x < 0);
    return true;
}

static int big_cmp(const BigInt *a, Value b)
{
    int sign = a->neg ? -1 : 1;
    const uint32_t *p;
    size_t len;
    uint32_t words[DBL_MAX_EXP / 32];

    if (b.type == RN_BIGINT) {
        if (a->neg != b.as.big->neg) return sign;
        p = b.as.big->limbs;
        len = b.as.big->len;
    } else if (b.type == RN_FLOAT) {
        double f = b.as.f;
        if (isinf(f)) return f > 0 ? -1 : 1;
        if (a->neg != (f < 0) || fabs(f) < 0x1p63) return sign;
        len = (size_t)ilogb(fabs(f)) / 32 + 1;
        double_words(fabs(f), words, len);
        p = words;
    } else {
        return sign;
    }
    if (a->len != len) return a->len > len ? sign : -sign;
    while (len) {
        --len;
        if (a->limbs[len] != p[len])
            return a->limbs[len] > p[len] ? sign : -sign;
    }
    return 0;
}

/* 2 denotes unordered. Never round an integer for comparison with a float. */
int num_cmp(Value a, Value b)
{
    if ((a.type == RN_FLOAT && isnan(a.as.f)) ||
        (b.type == RN_FLOAT && isnan(b.as.f))) return 2;
    if (a.type == RN_BIGINT) return big_cmp(a.as.big, b);
    if (b.type == RN_BIGINT) return -big_cmp(b.as.big, a);
    if (a.type == RN_FLOAT) {
        if (b.type == RN_FLOAT) return (a.as.f > b.as.f) - (a.as.f < b.as.f);
        return -small_cmp(b.as.i, a.as.f);
    }
    if (b.type == RN_FLOAT) return small_cmp(a.as.i, b.as.f);
    return (a.as.i > b.as.i) - (a.as.i < b.as.i);
}
