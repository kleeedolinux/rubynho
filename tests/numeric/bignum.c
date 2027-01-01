#include "internal.h"
#include <stdio.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s (%s)\n", __FILE__, __LINE__, #expr, rn_lasterror(L)); \
        rn_close(L); \
        return 1; \
    } \
} while (0)

static bool big(rn_State *L, Value n, int base, const char *expected)
{
    return n.type == RN_BIGINT && rn_name_is(rn_big_string(L, n.as.big, base), expected);
}

static bool small(Value n, int64_t expected)
{
    return n.type == RN_INTEGER && n.as.i == expected;
}

int main(void)
{
    rn_State *L = rn_open();
    CHECK(L);
    Value n, x, neg, product;
    Value one = rn_int(1), min = rn_int(INT64_MIN), max = rn_int(INT64_MAX);

    /* Ruby integers change representation exactly at the signed limits. */
    CHECK(rn_binary(L, OP_ADD, max, one, &n) && big(L, n, 10, "9223372036854775808"));
    CHECK(rn_unary(L, OP_NEG, n, &x) && small(x, INT64_MIN));
    CHECK(rn_binary(L, OP_SUB, min, one, &n) && big(L, n, 10, "-9223372036854775809"));
    CHECK(rn_binary(L, OP_ADD, n, one, &x) && small(x, INT64_MIN));
    CHECK(rn_binary(L, OP_DIV, min, rn_int(-1), &n) && big(L, n, 16, "8000000000000000"));
    CHECK(rn_binary(L, OP_MOD, min, rn_int(-1), &n) && small(n, 0));

    const char digits[] = "18_446_744_073_709_551_617"; /* 2**64 + 1 */
    CHECK(rn_parse_integer(L, digits, sizeof digits - 1, 10, &x));
    CHECK(big(L, x, 36, "3w5e11264sgsh"));
    CHECK(rn_unary(L, OP_NEG, x, &neg) && big(L, neg, 16, "-10000000000000001"));
    for (int base = 2; base <= 36; ++base) {
        String *s = rn_big_string(L, neg.as.big, base);
        CHECK(s && rn_parse_integer(L, s->data, s->len, base, &n));
        CHECK(big(L, n, 10, "-18446744073709551617"));
    }
    CHECK(rn_binary(L, OP_CMP, x, rn_float(0x1p64), &n) && small(n, 1));
    CHECK(rn_binary(L, OP_ADD, x, neg, &n) && small(n, 0));
    CHECK(rn_binary(L, OP_POW, rn_int(2), rn_int(128), &n));
    CHECK(big(L, n, 10, "340282366920938463463374607431768211456"));

    /* The mixed signs exercise floor rounding with a multi-word divisor. */
    Value y = rn_int(4294967297), minus_y = rn_int(-4294967297);
    CHECK(rn_binary(L, OP_MUL, x, y, &product));
    CHECK(big(L, product, 10, "79228162532711081671548469249"));
    CHECK(rn_binary(L, OP_DIV, product, x, &n) && small(n, y.as.i));
    CHECK(rn_binary(L, OP_MOD, product, x, &n) && small(n, 0));
    CHECK(rn_binary(L, OP_DIV, neg, y, &n) && small(n, -4294967296));
    CHECK(rn_binary(L, OP_MOD, neg, y, &n) && small(n, 4294967295));
    CHECK(rn_binary(L, OP_MOD, x, minus_y, &n) && small(n, -4294967295));
    CHECK(rn_binary(L, OP_MOD, neg, minus_y, &n) && small(n, -2));

    /* One below a multiple of x. The low limb corrects a trial digit,
     * then negative floor division carries across two whole words. */
    const char near[] = "10000000000000000ffffffffffffffff";
    CHECK(rn_parse_integer(L, near, sizeof near - 1, 16, &product));
    CHECK(rn_binary(L, OP_DIV, product, x, &n) && big(L, n, 16, "ffffffffffffffff"));
    CHECK(rn_binary(L, OP_DIV, product, neg, &n) && big(L, n, 16, "-10000000000000000"));
    CHECK(rn_binary(L, OP_MOD, product, neg, &n) && small(n, -1));

    CHECK(rn_unary(L, OP_BNOT, x, &n) && big(L, n, 10, "-18446744073709551618"));
    CHECK(rn_binary(L, OP_AND, neg, y, &n) && small(n, y.as.i));
    CHECK(rn_binary(L, OP_XOR, neg, y, &n) && big(L, n, 10, "-18446744078004518914"));
    CHECK(rn_binary(L, OP_OR, neg, x, &n) && small(n, -1));
    CHECK(rn_binary(L, OP_SHR, neg, rn_int(33), &n) && small(n, -2147483649));
    CHECK(rn_binary(L, OP_SHL, x, rn_int(-64), &n) && small(n, 1));
    CHECK(!rn_binary(L, OP_DIV, x, rn_int(0), &n) && rn_status(L) == RN_ZERO_DIVISION);
    rn_close(L);

    /* A single arithmetic opcode must still respect the work budget. */
    rn_Config config = rn_default_config();
    config.instruction_limit = 8;
    L = rn_newstate(&config);
    CHECK(L);
    CHECK(!rn_binary(L, OP_SHL, one, rn_int(4096), &n));
    CHECK(rn_status(L) == RN_LIMIT);
    rn_close(L);
    return 0;
}
