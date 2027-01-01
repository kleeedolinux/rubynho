#include "internal.h"
#include "numeric/small.h"
#include <math.h>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

static void check(rn_State *L, Op op, Value a, Value b, Value expected) {
    Value actual;
    assert(rn_binary(L, op, a, b, &actual));
    assert(actual.type == expected.type);
    switch (actual.type) {
    case RN_INTEGER: assert(actual.as.i == expected.as.i); break;
    case RN_BOOL: assert(actual.as.boolean == expected.as.boolean); break;
    case RN_FLOAT:
        if (isnan(expected.as.f)) assert(isnan(actual.as.f));
        else assert(actual.as.f == expected.as.f);
        break;
    case RN_NIL: break;
    default: assert(0);
    }
}

static void integers(rn_State *L) {
    const int64_t cases[][4] = {
        /* dividend, divisor, floor quotient, remainder with divisor's sign */
        {7, 3, 2, 1}, {-7, 3, -3, 2}, {7, -3, -3, -2}, {-7, -3, 2, -1},
        {-6, 3, -2, 0}, {INT64_MIN, 1, INT64_MIN, 0}, {1, INT64_MIN, -1, INT64_MIN + 1},
        {INT64_MIN, INT64_MAX, -2, INT64_MAX - 1}, {INT64_MIN, INT64_MIN, 1, 0},
        {INT64_MAX, INT64_MIN, -1, -1}, {INT64_MIN, -3, INT64_MAX / 3, -2}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        Value a = rn_int(cases[i][0]), b = rn_int(cases[i][1]);
        Value result;
        assert(num_small(OP_DIV, a.as.i, b.as.i, &result) && result.as.i == cases[i][2]);
        assert(num_small(OP_MOD, a.as.i, b.as.i, &result) && result.as.i == cases[i][3]);
        check(L, OP_DIV, a, b, rn_int(cases[i][2]));
        check(L, OP_MOD, a, b, rn_int(cases[i][3]));
    }
    Value original = rn_int(INT64_MIN);
    assert(!num_small(OP_DIV, original.as.i, -1, &original) && original.as.i == INT64_MIN);
    assert(!num_small(OP_DIV, original.as.i, 0, &original) && original.as.i == INT64_MIN);
    assert(!num_small(OP_MOD, original.as.i, 0, &original) && original.as.i == INT64_MIN);
    check(L, OP_MOD, rn_int(INT64_MIN), rn_int(-1), rn_int(0));
    check(L, OP_ADD, rn_int(INT64_MIN), rn_int(INT64_MAX), rn_int(-1));
    check(L, OP_POW, rn_int(-3), rn_int(5), rn_int(-243));
    check(L, OP_POW, rn_int(0), rn_int(0), rn_int(1));
    check(L, OP_SHR, rn_int(-5), rn_int(1), rn_int(-3));
    check(L, OP_SHL, rn_int(8), rn_int(-2), rn_int(2));
    Value out;
    assert(rn_unary(L, OP_BNOT, rn_int(0), &out) && out.type == RN_INTEGER && out.as.i == -1);
    assert(rn_unary(L, OP_NOT, rn_int(0), &out) && out.type == RN_BOOL && !out.as.boolean);
    assert(!rn_binary(L, OP_DIV, rn_int(1), rn_int(0), &out));
    assert(rn_status(L) == RN_ZERO_DIVISION);
    rn_clearerror(L);
}

static void mixed(rn_State *L) {
    check(L, OP_MUL, rn_float(-1.5), rn_int(3), rn_float(-4.5));
    check(L, OP_DIV, rn_int(7), rn_float(2), rn_float(3.5));
    check(L, OP_MOD, rn_float(7.5), rn_int(-2), rn_float(-0.5));
    check(L, OP_POW, rn_float(9), rn_float(0.5), rn_float(3));
    check(L, OP_DIV, rn_int(1), rn_float(-0.0), rn_float(-INFINITY));
    check(L, OP_DIV, rn_float(0), rn_float(0), rn_float(NAN));
    check(L, OP_CMP, rn_float(NAN), rn_int(1), rn_nil());
    check(L, OP_EQ, rn_float(NAN), rn_float(NAN), rn_bool(false));
    check(L, OP_NE, rn_float(NAN), rn_float(NAN), rn_bool(true));
    /* Rounding the integer to a double before comparison loses the low bit. */
    check(L, OP_GT, rn_int(INT64_C(9007199254740993)), rn_float(0x1p53), rn_bool(true));
    check(L, OP_LT, rn_int(INT64_MAX), rn_float(0x1p63), rn_bool(true));
    check(L, OP_EQ, rn_float(-0x1p63), rn_int(INT64_MIN), rn_bool(true));
    Value out;
    assert(rn_unary(L, OP_NEG, rn_float(0.0), &out) && out.type == RN_FLOAT);
    assert(out.as.f == 0.0 && signbit(out.as.f));
    assert(!rn_binary(L, OP_MOD, rn_int(1), rn_float(0.0), &out));
    assert(rn_status(L) == RN_ZERO_DIVISION);
    rn_clearerror(L);
}

static Value method(rn_State *L, Value recv, const char *name, const Value *arg) {
    String *s = rn_string(L, name, strlen(name));
    Value out;
    assert(s && rn_numeric_method(L, recv, s, arg != NULL, arg, rn_nil(), &out));
    return out;
}

int main(void) {
    rn_State *L = rn_open();
    assert(L);
    integers(L);
    mixed(L);
    Value out = method(L, rn_float(-1.5), "round", NULL);
    assert(out.type == RN_INTEGER && out.as.i == -2);
    out = method(L, rn_int(-3), "odd?", NULL);
    assert(out.type == RN_BOOL && out.as.boolean);
    Value divisor = rn_int(3);
    out = method(L, rn_int(-7), "remainder", &divisor);
    assert(out.type == RN_INTEGER && out.as.i == -1);
    Value base = rn_int(16);
    out = method(L, rn_int(-255), "to_s", &base);
    assert(out.type == RN_STRING && rn_name_is(out.as.str, "-ff"));
    /* Exercise method discovery, not only the numeric helper entry points. */
    assert(rn_eval(L, "Integer.sqrt((2 ** 126) - 1)") == RN_OK);
    assert(rn_isinteger(L, -1) && rn_tointeger(L, -1) == INT64_MAX);
    assert(rn_eval(L, "17.clamp(2..5).pow(13, 23)") == RN_OK);
    assert(rn_isinteger(L, -1) && rn_tointeger(L, -1) == 21);
    assert(rn_eval(L, "(2 ** 100).between?(2 ** 99, 2 ** 101)") == RN_OK);
    assert(rn_type(L, -1) == RN_BOOL && rn_toboolean(L, -1));
    assert(rn_status(L) == RN_OK);
    rn_close(L);
    return 0;
}
