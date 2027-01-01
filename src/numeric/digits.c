#include "num.h"

/* A digit contributes at most six bits. Bound both limb sizing and the
 * shared scratch and output allocation below, including on 32-bit hosts. */
_Static_assert(NUM_MAX_LIMBS <= (SIZE_MAX - 31) / (32 * 6),
               "integer conversion buffers must fit in size_t");

static const char radix_digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";

static unsigned digit_value(char c)
{
    if (c >= '0' && c <= '9') return (unsigned)(c - '0');
    if (c >= 'a' && c <= 'z') return (unsigned)(c - 'a') + 10;
    if (c >= 'A' && c <= 'Z') return (unsigned)(c - 'A') + 10;
    return 36;
}

static bool valid_base(rn_State *L, int base)
{
    if (base >= 2 && base <= 36) return true;
    rn_fail(L, RN_ARGUMENT, "invalid radix %d", base);
    return false;
}

/* Number of bits per digit for power-of-two bases. */
static unsigned digit_bits(unsigned radix)
{
    if ((radix & (radix - 1)) != 0) return 0;
    unsigned bits = 0;
    while (radix > 1) {
        radix >>= 1;
        ++bits;
    }
    return bits;
}

/* Pack power-of-two input directly, including octal and base 32 where a
 * digit may straddle two limbs. The accumulator holds at most 36 bits. */
static size_t pack_digits(uint32_t *dst, const char *s, size_t len, unsigned bits)
{
    size_t count = 0;
    uint64_t acc = 0;
    unsigned used = 0;
    while (len) {
        char c = s[--len];
        if (c == '_') continue;
        acc |= (uint64_t)digit_value(c) << used;
        used += bits;
        if (used >= 32) {
            dst[count++] = (uint32_t)acc;
            acc >>= 32;
            used -= 32;
        }
    }
    if (acc) dst[count++] = (uint32_t)acc;
    return count;
}

/* Multiply-add one full group of digits at a time. Each factor and each
 * carry fit in one word, so the unsigned intermediate cannot overflow. */
static bool accumulate(rn_State *L, uint32_t *dst, size_t cap, const char *s,
                       size_t len, unsigned radix, size_t *count)
{
    size_t n = 0;
    uint32_t factor = 1, chunk = 0;
    for (size_t i = 0; i < len; ++i) {
        if (s[i] == '_') continue;
        factor *= radix;
        chunk = chunk * radix + digit_value(s[i]);
        if (factor <= UINT32_MAX / radix && i + 1 != len) continue;
        if (!rn_charge(L, n + 1)) return false;
        uint64_t carry = chunk;
        for (size_t j = 0; j < n; ++j) {
            carry += (uint64_t)dst[j] * factor;
            dst[j] = (uint32_t)carry;
            carry >>= 32;
        }
        if (carry) {
            if (n == cap) return rn_fail(L, RN_LIMIT, "integer too large");
            dst[n++] = (uint32_t)carry;
        }
        factor = 1;
        chunk = 0;
    }
    *count = n;
    return true;
}

size_t num_decimal(char buf[NUM_DECIMAL_BYTES], int64_t n)
{
    uint64_t value = num_abs(n);
    size_t start = NUM_DECIMAL_BYTES;
    /* Keep division by a constant in decimal conversions. */
    do {
        buf[--start] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    if (n < 0) buf[--start] = '-';
    return start;
}

String *num_int_string(rn_State *L, int64_t n, int base)
{
    if (!valid_base(L, base)) return NULL;
    char buf[65];
    size_t start;
    if (base == 10) {
        size_t off = sizeof buf - NUM_DECIMAL_BYTES;
        start = off + num_decimal(buf + off, n);
    } else {
        unsigned radix = (unsigned)base;
        uint64_t value = num_abs(n);
        start = sizeof buf;
        do {
            buf[--start] = radix_digits[value % radix];
            value /= radix;
        } while (value);
        if (n < 0) buf[--start] = '-';
    }
    String *s = rn_string(L, buf + start, sizeof buf - start);
    if (s) s->chars = UINT16_MAX;
    return s;
}

static size_t unpack_digits(char *buf, size_t start, const uint32_t *src,
                            size_t count, unsigned bits)
{
    uint64_t acc = 0;
    unsigned used = 0;
    uint64_t mask = (UINT64_C(1) << bits) - 1;
    for (size_t i = 0; i < count; ++i) {
        acc |= (uint64_t)src[i] << used;
        used += 32;
        while (used >= bits && (i + 1 < count || acc != 0)) {
            buf[--start] = radix_digits[acc & mask];
            acc >>= bits;
            used -= bits;
        }
    }
    if (acc) buf[--start] = radix_digits[acc];
    return start;
}

/* Divide by the largest single-word power of radix. Low groups must be
 * left padded to the group width to preserve zeros between groups. */
static bool divide_digits(rn_State *L, char *buf, size_t *start, uint32_t *tmp,
                          size_t count, unsigned radix)
{
    uint32_t factor = radix;
    unsigned width = 1;
    while (factor <= UINT32_MAX / radix) {
        factor *= radix;
        ++width;
    }
    while (count) {
        if (!rn_charge(L, count)) return false;
        uint64_t rem = 0;
        for (size_t i = count; i > 0; --i) {
            uint64_t word = (rem << 32) | tmp[i - 1];
            tmp[i - 1] = (uint32_t)(word / factor);
            rem = word % factor;
        }
        while (count && tmp[count - 1] == 0) --count;
        for (unsigned i = 0; i < width; ++i) {
            buf[--*start] = radix_digits[rem % radix];
            rem /= radix;
            if (!count && !rem) break;
        }
    }
    return true;
}

bool rn_parse_integer(rn_State *L, const char *s, size_t len, int base, Value *out)
{
    if (!valid_base(L, base)) return false;
    if (!s || !len) return rn_fail(L, RN_SYNTAX, "empty integer");
    if (len >= 64 && !rn_charge(L, len / 8)) return false;
    unsigned radix = (unsigned)base;
    bool neg = s[0] == '-';
    size_t pos = neg || s[0] == '+';
    size_t first = 0, significant = 0;
    uint64_t mag = 0, limit = (uint64_t)INT64_MAX + (neg ? 1u : 0u);
    uint64_t cutoff = limit / radix, last = limit % radix;
    bool large = false, digit = false;
    for (; pos < len; ++pos) {
        if (digit && s[pos] == '_') {
            digit = false;
            continue;
        }
        unsigned d = digit_value(s[pos]);
        if (d >= radix) return rn_fail(L, RN_SYNTAX, "invalid integer digit");
        digit = true;
        if (d && !significant) first = pos;
        if (d || significant) ++significant;
        if (!large) {
            if (mag > cutoff || (mag == cutoff && d > last)) large = true;
            else mag = mag * radix + d;
        }
    }
    if (!digit) return rn_fail(L, RN_SYNTAX, "missing integer digit");
    if (!large) {
        if (mag > INT64_MAX) *out = rn_int(INT64_MIN);
        else *out = rn_int(neg ? -(int64_t)mag : (int64_t)mag);
        return true;
    }

    if (significant > NUM_MAX_LIMBS * 32u)
        return rn_fail(L, RN_LIMIT, "integer too large");
    unsigned bits = digit_bits(radix);
    size_t cap;
    if (bits) {
        size_t width = (significant - 1) * bits;
        for (unsigned d = digit_value(s[first]); d; d >>= 1) ++width;
        cap = (width + 31) / 32;
        if (cap > NUM_MAX_LIMBS) return rn_fail(L, RN_LIMIT, "integer too large");
    } else {
        unsigned upper = 0;
        for (unsigned d = radix - 1; d; d >>= 1) ++upper;
        cap = (significant * upper + 31) / 32;
        if (cap > NUM_MAX_LIMBS) cap = NUM_MAX_LIMBS;
    }
    BigInt *n = num_alloc(L, cap);
    if (!n) return false;
    size_t count;
    if (bits) count = pack_digits(n->limbs, s + first, len - first, bits);
    else if (!accumulate(L, n->limbs, cap, s + first, len - first, radix, &count))
        return false;
    *out = num_finish(n, count, neg);
    return true;
}

String *rn_big_string(rn_State *L, BigInt *n, int base)
{
    if (!valid_base(L, base)) return NULL;
    size_t count = n->len;
    if (!count) return rn_string(L, "0", 1);
    if (!rn_charge(L, count)) return NULL;
    unsigned radix = (unsigned)base, bits = digit_bits(radix);
    /* floor(log2(radix)) gives a safe upper bound on the digit count. */
    unsigned lower = 1;
    for (unsigned d = radix >> 1; d > 1; d >>= 1) ++lower;
    size_t cap = (count * 32 + lower - 1) / lower + 1;
    size_t scratch = bits ? 0 : count * sizeof(uint32_t);
    uint32_t *tmp = rn_resize(L, NULL, 0, scratch + cap);
    if (!tmp) return NULL;
    char *buf = (char *)tmp + scratch;
    size_t start = cap;
    bool ok = true;
    if (bits) start = unpack_digits(buf, start, n->limbs, count, bits);
    else {
        memcpy(tmp, n->limbs, scratch);
        ok = divide_digits(L, buf, &start, tmp, count, radix);
    }
    if (ok && n->neg) buf[--start] = '-';
    String *result = ok ? rn_string(L, buf + start, cap - start) : NULL;
    rn_resize(L, tmp, scratch + cap, 0);
    return result;
}
