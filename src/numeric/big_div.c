#include "num.h"

static uint32_t normalize(uint32_t *dst, const uint32_t *src, size_t n, unsigned shift)
{
    uint64_t carry = 0;
    for (size_t i = 0; i < n; i++) {
        carry |= (uint64_t)src[i] << shift;
        dst[i] = (uint32_t)carry;
        carry >>= 32;
    }
    return (uint32_t)carry;
}

/* Knuth's normalized long division, base 2^32. The extra high word in u
 * holds normalization carry. The low m words end up holding the remainder.
 * Requires n >= m >= 2. q may be NULL for modulo. */
static void divide_words(uint32_t *u, uint32_t *v, uint32_t *q,
                         const uint32_t *x, size_t n, const uint32_t *y, size_t m)
{
    unsigned shift = 0;
    for (uint32_t hi = y[m - 1]; hi < UINT32_C(0x80000000); hi <<= 1) shift++;
    u[n] = normalize(u, x, n, shift);
    normalize(v, y, m, shift);

    uint32_t d = v[m - 1];
    for (size_t j = n - m + 1; j > 0;) {
        j--;
        uint32_t *p = u + j;
        uint64_t top = ((uint64_t)p[m] << 32) | p[m - 1];
        uint64_t digit = p[m] == d ? UINT32_MAX : top / d;
        uint64_t rem = top - digit * d;
        while (rem <= UINT32_MAX && digit * v[m - 2] > ((rem << 32) | p[m - 2])) {
            digit--;
            rem += d;
        }
        /* The trial digit is now either exact or one too large. */
        uint64_t borrow = 0;
        for (size_t i = 0; i < m; i++) {
            uint64_t product = digit * v[i] + borrow;
            borrow = (product >> 32) + (p[i] < (uint32_t)product);
            p[i] -= (uint32_t)product;
        }
        if (p[m] < borrow) {
            digit--;
            uint64_t carry = 0;
            for (size_t i = 0; i < m; i++) {
                carry += (uint64_t)p[i] + v[i];
                p[i] = (uint32_t)carry;
                carry >>= 32;
            }
        }
        if (q) q[j] = (uint32_t)digit;
    }
    u[m] = 0;
    if (shift) {
        for (size_t i = 0; i < m; i++) {
            u[i] = (u[i] >> shift) | (u[i + 1] << (32 - shift));
        }
    }
}

static uint32_t divide_word(uint32_t *q, const uint32_t *x, size_t n, uint32_t y)
{
    uint64_t r = 0;
    for (size_t i = n; i > 0; i--) {
        r = (r << 32) | x[i - 1];
        if (q) q[i - 1] = (uint32_t)(r / y);
        r %= y;
    }
    return (uint32_t)r;
}

/* For unlike signs, floor division rounds away from zero on a nonzero
 * remainder. Its paired modulus is then |divisor| - |remainder|. */
static void round_floor(uint32_t *q, size_t qlen, uint32_t *r,
                        const uint32_t *y, size_t m)
{
    size_t nonzero = 0;
    while (nonzero < m && r[nonzero] == 0) nonzero++;
    if (nonzero == m) return;

    if (q) {
        for (size_t i = 0; i < qlen; i++) {
            if (++q[i] != 0) break;
        }
    } else {
        uint64_t borrow = 0;
        for (size_t i = 0; i < m; i++) {
            uint64_t sub = r[i] + borrow;
            r[i] = y[i] - (uint32_t)sub;
            borrow = y[i] < sub;
        }
    }
}

bool num_big_div(rn_State *L, Op op, Value a, Value b, Value *out)
{
    uint32_t xs[2], ys[2];
    NumView x = num_view(a, xs), y = num_view(b, ys);
    size_t n = x.len, m = y.len;
    bool neg = x.neg != y.neg;
    bool quotient = op == OP_DIV;

    if (!m) return rn_fail(L, RN_ZERO_DIVISION, "divided by 0");
    if (!n || n < m) {
        if (quotient) *out = rn_int(n && neg ? -1 : 0);
        else if (n && neg) return num_big_ops(L, OP_ADD, a, b, out);
        else *out = a;
        return true;
    }
    if (!rn_charge(L, n + (uint64_t)(n - m + 1) * m)) return false;

    if (m == 1 && !quotient) {
        uint32_t rem = divide_word(NULL, x.limbs, n, y.limbs[0]);
        if (neg && rem) rem = y.limbs[0] - rem;
        *out = rn_int(y.neg ? -(int64_t)rem : (int64_t)rem);
        return true;
    }

    /* q may need one extra limb when rounding up. For m = 1, |q| <= |x|. */
    size_t qlen = m == 1 ? n : n - m + 2;
    BigInt *result = num_alloc(L, quotient ? qlen : m);
    if (!result) return false;
    uint32_t *q = quotient ? result->limbs : NULL;
    if (m == 1) {
        uint32_t rem = divide_word(q, x.limbs, n, y.limbs[0]);
        if (neg) round_floor(q, qlen, &rem, y.limbs, m);
    } else {
        size_t bytes = (n + 1 + m) * sizeof(uint32_t);
        uint32_t *u = rn_resize(L, NULL, 0, bytes);
        if (!u) return false;
        divide_words(u, u + n + 1, q, x.limbs, n, y.limbs, m);
        if (neg) round_floor(q, qlen, u, y.limbs, m);
        if (!quotient) memcpy(result->limbs, u, m * sizeof(uint32_t));
        rn_resize(L, u, bytes, 0);
    }
    *out = num_finish(result, quotient ? qlen : m, quotient ? neg : y.neg);
    return true;
}
