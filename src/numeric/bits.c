#include "num.h"

/* Convert bit patterns without an out-of-range unsigned-to-signed cast. */
static int64_t signed_word(uint64_t bits)
{
    return bits <= INT64_MAX ? (int64_t)bits : -1 - (int64_t)~bits;
}

static uint64_t combine(Op op, uint64_t x, uint64_t y)
{
    if (op == OP_AND) return x & y;
    if (op == OP_OR) return x | y;
    return x ^ y;
}

/* Carry starts at one for a negative number. Complementing one word at a
 * time works both to and from infinite two's complement representation. */
static uint32_t complement(uint32_t word, bool neg, uint32_t *carry)
{
    if (!neg) return word;
    uint64_t acc = (uint64_t)(uint32_t)~word + *carry;
    *carry = (uint32_t)(acc >> 32);
    return (uint32_t)acc;
}

/* A negative arithmetic shift rounds toward minus infinity. Add one to
 * the shifted magnitude iff a discarded bit was set. Returns final carry. */
static uint32_t shift_right(uint32_t *dst, const uint32_t *src, size_t len,
                            size_t words, unsigned bits, bool neg)
{
    uint64_t carry = 0;
    if (neg) {
        uint32_t lost = src[words] & ((UINT32_C(1) << bits) - 1);
        for (size_t i = 0; i < words; ++i) lost |= src[i];
        carry = lost != 0;
    }
    for (size_t i = words; i < len; ++i) {
        uint64_t pair = src[i];
        if (i + 1 < len) pair |= (uint64_t)src[i + 1] << 32;
        carry += (uint32_t)(pair >> bits);
        dst[i - words] = (uint32_t)carry;
        carry >>= 32;
    }
    return (uint32_t)carry;
}

static uint32_t shift_left(uint32_t *dst, const uint32_t *src, size_t len,
                           size_t words, unsigned bits)
{
    uint64_t carry = 0;
    for (size_t i = 0; i < len; ++i) {
        carry |= (uint64_t)src[i] << bits;
        dst[words + i] = (uint32_t)carry;
        carry >>= 32;
    }
    return (uint32_t)carry;
}

static bool big_combine(rn_State *L, Op op, Value a, Value b, Value *out)
{
    uint32_t ax[2], by[2];
    NumView x = num_view(a, ax), y = num_view(b, by);
    size_t n = x.len > y.len ? x.len : y.len;
    bool neg = combine(op, x.neg, y.neg) != 0;
    if (!rn_charge(L, n)) return false;
    BigInt *r = num_alloc(L, n + (neg && n < NUM_MAX_LIMBS));
    if (!r) return false;
    uint32_t cx = 1, cy = 1, cr = 1;
    for (size_t i = 0; i < n; ++i) {
        uint32_t u = complement(i < x.len ? x.limbs[i] : 0, x.neg, &cx);
        uint32_t v = complement(i < y.len ? y.limbs[i] : 0, y.neg, &cy);
        r->limbs[i] = complement((uint32_t)combine(op, u, v), neg, &cr);
    }
    if (neg && cr) {
        if (n == NUM_MAX_LIMBS) return rn_fail(L, RN_LIMIT, "integer too large");
        r->limbs[n++] = cr;
    }
    *out = num_finish(r, n, neg);
    return true;
}

static bool shift(rn_State *L, bool left, Value a, Value b, Value *out)
{
    if ((a.type == RN_INTEGER && !a.as.i) || (b.type == RN_INTEGER && !b.as.i)) {
        *out = a;
        return true;
    }
    bool reverse = b.type == RN_BIGINT ? b.as.big->neg : b.as.i < 0;
    left = left != reverse;
    uint64_t count = b.type == RN_BIGINT ? UINT64_MAX : num_abs(b.as.i);

    if (a.type == RN_INTEGER) {
        uint64_t x = (uint64_t)a.as.i;
        if (!left) {
            if (count >= 64) *out = rn_int(a.as.i < 0 ? -1 : 0);
            else if (a.as.i < 0) *out = rn_int(-1 - (int64_t)(~x >> count));
            else *out = rn_int((int64_t)(x >> count));
            return true;
        }
        uint64_t mag = num_abs(a.as.i);
        uint64_t limit = (uint64_t)INT64_MAX + (a.as.i < 0);
        if (count < 64 && mag <= (limit >> count)) {
            *out = rn_int(signed_word(x << count));
            return true;
        }
    }
    uint32_t ax[2];
    NumView x = num_view(a, ax);
    if (!x.len) {
        *out = rn_int(0);
        return true;
    }
    uint64_t whole = count / 32;
    unsigned bits = (unsigned)(count % 32);
    if (!left && whole >= x.len) {
        *out = rn_int(x.neg ? -1 : 0);
        return true;
    }
    if (left && b.type == RN_BIGINT) return rn_fail(L, RN_RANGE, "shift width too big");
    if (left && whole > NUM_MAX_LIMBS - x.len)
        return rn_fail(L, RN_LIMIT, "integer too large");
    size_t words = (size_t)whole;
    size_t n = left ? x.len + words : x.len - words;
    /* Right rounding can add one more word only for whole-word shifts. */
    bool extra = left ? bits && (x.limbs[x.len - 1] >> (32 - bits)) : !bits && x.neg;
    if (n + extra > NUM_MAX_LIMBS) return rn_fail(L, RN_LIMIT, "integer too large");
    if (!rn_charge(L, left ? n : x.len)) return false;
    BigInt *r = num_alloc(L, n + extra);
    if (!r) return false;
    uint32_t carry = left ? shift_left(r->limbs, x.limbs, x.len, words, bits)
                          : shift_right(r->limbs, x.limbs, x.len, words, bits, x.neg);
    if (carry) r->limbs[n++] = carry;
    *out = num_finish(r, n, x.neg);
    return true;
}

bool num_bits(rn_State *L, Op op, Value a, Value b, Value *out)
{
    bool shifting = op == OP_SHL || op == OP_SHR;
    if (shifting && b.type == RN_FLOAT && !num_double_int(L, b.as.f, &b)) return false;
    if (!num_is_int(a) || !num_is_int(b))
        return rn_fail(L, RN_TYPE, "expected integer operands");
    if (shifting) return shift(L, op == OP_SHL, a, b, out);
    if (op != OP_AND && op != OP_OR && op != OP_XOR)
        return rn_fail(L, RN_TYPE, "invalid bitwise operator");
    if (a.type == RN_INTEGER && b.type == RN_INTEGER) {
        uint64_t bits = combine(op, (uint64_t)a.as.i, (uint64_t)b.as.i);
        *out = rn_int(signed_word(bits));
        return true;
    }
    return big_combine(L, op, a, b, out);
}
