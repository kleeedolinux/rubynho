#include "num.h"

/* Inputs are ordered by magnitude, so n >= m. */
static uint32_t add_words(uint32_t *dst, const uint32_t *x, size_t n,
                          const uint32_t *y, size_t m)
{
    uint64_t carry = 0;
    for (size_t i = 0; i < n; i++) {
        carry += (uint64_t)x[i] + (i < m ? y[i] : 0);
        dst[i] = (uint32_t)carry;
        carry >>= 32;
    }
    return (uint32_t)carry;
}

static void subtract_words(uint32_t *dst, const uint32_t *x, size_t n,
                           const uint32_t *y, size_t m)
{
    uint64_t borrow = 0;
    for (size_t i = 0; i < n; i++) {
        uint64_t d = (UINT64_C(1) << 32) + x[i] - (i < m ? y[i] : 0) - borrow;
        dst[i] = (uint32_t)d;
        borrow = 1 - (d >> 32);
    }
}

/* dst starts zeroed. One product plus two words fits exactly in uint64_t. */
static uint32_t multiply_words(uint32_t *dst, const uint32_t *x, size_t n,
                               const uint32_t *y, size_t m)
{
    uint64_t carry = 0;
    for (size_t j = 0; j < m; j++) {
        carry = 0;
        for (size_t i = 0; i < n; i++) {
            carry += (uint64_t)y[j] * x[i] + dst[i + j];
            dst[i + j] = (uint32_t)carry;
            carry >>= 32;
        }
        if (j + 1 < m) dst[n + j] = (uint32_t)carry;
    }
    return (uint32_t)carry;
}

bool num_big_ops(rn_State *L, Op op, Value a, Value b, Value *out)
{
    uint32_t ax[2], bx[2];
    NumView x = num_view(a, ax), y = num_view(b, bx);
    bool product = op == OP_MUL;
    if (op == OP_SUB) y.neg = !y.neg;
    bool subtract = !product && x.neg != y.neg;

    if (!y.len || (!x.len && op != OP_SUB)) {
        *out = product ? rn_int(0) : (x.len ? a : b);
        return true;
    }
    uint64_t work = x.len + y.len;
    if (product) work += (uint64_t)x.len * y.len;
    if (!rn_charge(L, work)) return false;

    /* The larger magnitude determines the sign of a difference. */
    bool swap = x.len < y.len;
    if (subtract && x.len == y.len) {
        size_t i = x.len;
        while (i && x.limbs[i - 1] == y.limbs[i - 1]) --i;
        if (!i) {
            *out = rn_int(0);
            return true;
        }
        swap = x.limbs[i - 1] < y.limbs[i - 1];
    }
    if (swap) {
        NumView t = x;
        x = y;
        y = t;
    }

    /* At the size limit the result can still fit if carry is zero. */
    size_t len = product ? x.len + y.len - 1 : x.len;
    if (len > NUM_MAX_LIMBS) return rn_fail(L, RN_LIMIT, "integer too large");
    BigInt *z = num_alloc(L, len + (!subtract && len < NUM_MAX_LIMBS));
    if (!z) return false;

    uint32_t carry = 0;
    if (product)
        carry = multiply_words(z->limbs, x.limbs, x.len, y.limbs, y.len);
    else if (subtract)
        subtract_words(z->limbs, x.limbs, x.len, y.limbs, y.len);
    else
        carry = add_words(z->limbs, x.limbs, x.len, y.limbs, y.len);
    if (carry) {
        if (len == NUM_MAX_LIMBS) return rn_fail(L, RN_LIMIT, "integer too large");
        z->limbs[len++] = carry;
    }
    *out = num_finish(z, len, product ? x.neg != y.neg : x.neg);
    return true;
}
