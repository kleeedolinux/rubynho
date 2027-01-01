#include "num.h"

NumView num_view(Value v, uint32_t scratch[2])
{
    if (v.type == RN_BIGINT) {
        const BigInt *n = v.as.big;
        return (NumView){n->neg, n->len, n->limbs};
    }
    uint64_t mag = num_abs(v.as.i);
    scratch[0] = (uint32_t)mag;
    scratch[1] = (uint32_t)(mag >> 32);
    return (NumView){v.as.i < 0, scratch[1] ? 2u : (mag != 0), scratch};
}

BigInt *num_alloc(rn_State *L, size_t capacity)
{
    if (capacity > NUM_MAX_LIMBS) {
        rn_fail(L, RN_LIMIT, "integer too large");
        return NULL;
    }
    return rn_alloc_obj(L, RN_BIGINT, sizeof(BigInt) + capacity * sizeof(uint32_t));
}

Value num_finish(BigInt *n, size_t len, bool neg)
{
    while (len && !n->limbs[len - 1]) --len;
    if (!len) return rn_int(0);
    if (len <= 2) {
        uint64_t mag = n->limbs[0];
        if (len == 2) mag |= (uint64_t)n->limbs[1] << 32;
        if (mag <= INT64_MAX) return rn_int(neg ? -(int64_t)mag : (int64_t)mag);
        if (neg && mag == (UINT64_C(1) << 63)) return rn_int(INT64_MIN);
    }
    n->len = len;
    n->neg = neg;
    /* Integers are immutable. Compute once during the budgeted arithmetic
     * operation, including for keys nested in other collections. */
    uint64_t hash = (uint64_t)neg;
    for (size_t i = 0; i < len; ++i)
        hash = (hash ^ n->limbs[i]) * UINT64_C(1099511628211);
    n->hash = hash;
    return rn_obj(RN_BIGINT, n);
}

void rn_big_free(rn_State *L, BigInt *n)
{
    /* All limbs are part of the GC allocation. */
    (void)L;
    (void)n;
}

int rn_numeric_compare(Value a, Value b)
{
    return num_cmp(a, b);
}

uint64_t rn_big_hash(const BigInt *n)
{
    return n->hash;
}
