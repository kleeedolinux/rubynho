#include "num.h"
#include <float.h>

/* The argument count is checked after lookup so unknown methods can still
 * fall through to the rest of the class hierarchy. */
typedef enum {
    ABS, ABS2, ZERO, NONZERO, POSITIVE, NEGATIVE, INTEGER_P, FINITE, INFINITE,
    TO_I, TO_F, TO_S, IDENTITY, NEGATE, REAL_P, IMAG, ANGLE, NUMERATOR, DENOMINATOR,
    EVEN, ODD, SUCC, PRED, ORD, CHR, SIZE,    /* Integer only */
    NAN_P, NEXT_FLOAT, PREV_FLOAT             /* Float only */
} BasicMethod;

#define METHOD(s, op) {s, sizeof(s) - 1, op}
static const struct {
    char name[12];
    unsigned char length, op;
} numeric_methods[] = {
    METHOD("even?", EVEN), METHOD("odd?", ODD), METHOD("zero?", ZERO),
    METHOD("abs", ABS), METHOD("to_s", TO_S), METHOD("to_i", TO_I),
    METHOD("to_f", TO_F), METHOD("succ", SUCC), METHOD("next", SUCC),
    METHOD("pred", PRED), METHOD("+@", IDENTITY), METHOD("-@", NEGATE),
    METHOD("nonzero?", NONZERO), METHOD("positive?", POSITIVE),
    METHOD("negative?", NEGATIVE), METHOD("integer?", INTEGER_P),
    METHOD("finite?", FINITE), METHOD("infinite?", INFINITE),
    METHOD("nan?", NAN_P), METHOD("to_int", TO_I), METHOD("inspect", TO_S),
    METHOD("magnitude", ABS), METHOD("abs2", ABS2), METHOD("ord", ORD),
    METHOD("chr", CHR), METHOD("size", SIZE),
    METHOD("real?", REAL_P), METHOD("real", IDENTITY), METHOD("imag", IMAG),
    METHOD("imaginary", IMAG), METHOD("conj", IDENTITY), METHOD("conjugate", IDENTITY),
    METHOD("arg", ANGLE), METHOD("phase", ANGLE), METHOD("angle", ANGLE),
    METHOD("numerator", NUMERATOR), METHOD("denominator", DENOMINATOR),
    METHOD("next_float", NEXT_FLOAT), METHOD("prev_float", PREV_FLOAT)
};
#undef METHOD

static bool to_string(rn_State *L, Value n, int argc, const Value *argv, Value *out)
{
    int base = 10;
    if (argc == 1) {
        Value radix = argv[0];
        if (radix.type == RN_FLOAT && !num_double_int(L, radix.as.f, &radix))
            return false;
        if (!num_is_int(radix)) return rn_fail(L, RN_TYPE, "expected integer radix");
        if (radix.type == RN_BIGINT || radix.as.i < INT_MIN || radix.as.i > INT_MAX)
            return rn_fail(L, RN_RANGE, "radix out of range");
        base = (int)radix.as.i;
    }
    String *s;
    if (n.type == RN_BIGINT) s = rn_big_string(L, n.as.big, base);
    else if (n.type == RN_INTEGER) s = num_int_string(L, n.as.i, base);
    else s = rn_format(L, n, false);
    if (!s) return false;
    *out = rn_obj(RN_STRING, s);
    return true;
}

static bool fraction(rn_State *L, Value n, bool numerator, Value *out)
{
    if (n.type != RN_FLOAT || !isfinite(n.as.f) || trunc(n.as.f) == n.as.f) {
        if (numerator && n.type == RN_FLOAT && isfinite(n.as.f))
            return num_double_int(L, n.as.f, out);
        *out = numerator ? n : rn_int(1);
        return true;
    }
    /* Scale the exact binary fraction to a signed 53-bit integer, then
     * cancel powers of two shared with the denominator. */
    int exponent;
    int64_t m = (int64_t)ldexp(frexp(n.as.f, &exponent), DBL_MANT_DIG);
    int shift = DBL_MANT_DIG - exponent;
    while (shift > 0 && m % 2 == 0) {
        m /= 2;
        --shift;
    }
    if (!numerator) return rn_binary(L, OP_SHL, rn_int(1), rn_int(shift), out);
    *out = rn_int(m);
    return true;
}

bool num_basic_method(RN_METHOD_ARGS)
{
    (void)block;
    if (!rn_isnum(recv) || !name) return false;
    size_t i = 0;
    while (i < sizeof numeric_methods / sizeof numeric_methods[0]) {
        if (name->len == numeric_methods[i].length &&
            memcmp(name->data, numeric_methods[i].name, name->len) == 0) break;
        ++i;
    }
    if (i == sizeof numeric_methods / sizeof numeric_methods[0]) return false;
    BasicMethod op = (BasicMethod)numeric_methods[i].op;
    bool floating = recv.type == RN_FLOAT;
    if (op >= EVEN && (op >= NAN_P) != floating) return false;
    if (argc != 0 && !(argc == 1 && op == TO_S && !floating))
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments for %s", numeric_methods[i].name);

    switch (op) {
    case TO_S: return to_string(L, recv, argc, argv, out);
    case TO_F: *out = rn_float(num_double(recv)); break;
    case TO_I:
        if (floating) return num_double_int(L, recv.as.f, out);
        *out = recv;
        break;
    case ZERO: *out = rn_bool(num_cmp(recv, rn_int(0)) == 0); break;
    case NONZERO: *out = num_cmp(recv, rn_int(0)) == 0 ? rn_nil() : recv; break;
    case POSITIVE: *out = rn_bool(num_cmp(recv, rn_int(0)) == 1); break;
    case NEGATIVE: *out = rn_bool(num_cmp(recv, rn_int(0)) == -1); break;
    case INTEGER_P: *out = rn_bool(!floating); break;
    case FINITE: *out = rn_bool(!floating || isfinite(recv.as.f)); break;
    case INFINITE:
        *out = floating && isinf(recv.as.f) ? rn_int(signbit(recv.as.f) ? -1 : 1) : rn_nil();
        break;
    case NAN_P: *out = rn_bool(isnan(recv.as.f)); break;
    case NEXT_FLOAT: *out = rn_float(nextafter(recv.as.f, INFINITY)); break;
    case PREV_FLOAT: *out = rn_float(nextafter(recv.as.f, -INFINITY)); break;
    case EVEN:
    case ODD: {
        uint32_t low = recv.type == RN_INTEGER ? (uint32_t)recv.as.i : recv.as.big->limbs[0];
        *out = rn_bool((low & 1u) == (unsigned)(op == ODD));
        break;
    }
    case SUCC: return rn_binary(L, OP_ADD, recv, rn_int(1), out);
    case PRED: return rn_binary(L, OP_SUB, recv, rn_int(1), out);
    case NEGATE: return rn_unary(L, OP_NEG, recv, out);
    case ABS:
        if (floating) *out = rn_float(fabs(recv.as.f));
        else if (num_cmp(recv, rn_int(0)) < 0) return rn_unary(L, OP_NEG, recv, out);
        else *out = recv;
        break;
    case ABS2: return rn_binary(L, OP_MUL, recv, recv, out);
    case CHR: {
        if (recv.type != RN_INTEGER || recv.as.i < 0 || recv.as.i > 255)
            return rn_fail(L, RN_RANGE, "integer out of char range");
        unsigned char c = (unsigned char)recv.as.i;
        *out = rn_str(L, (const char *)&c, 1);
        return out->type == RN_STRING;
    }
    case SIZE: {
        size_t bytes = sizeof(int64_t);
        if (recv.type == RN_BIGINT) {
            const BigInt *n = recv.as.big;
            bytes = (n->len - 1) * sizeof(uint32_t);
            for (uint32_t top = n->limbs[n->len - 1]; top; top >>= 8) ++bytes;
        }
        *out = rn_int((int64_t)bytes);
        break;
    }
    case ORD:
    case IDENTITY: *out = recv; break;
    case REAL_P: *out = rn_bool(true); break;
    case IMAG: *out = rn_int(0); break;
    case ANGLE:
        if (floating && isnan(recv.as.f)) *out = recv;
        else if (floating ? signbit(recv.as.f) : num_cmp(recv, rn_int(0)) < 0)
            *out = rn_float(0x1.921fb54442d18p+1);
        else *out = rn_int(0);
        break;
    case NUMERATOR:
    case DENOMINATOR: return fraction(L, recv, op == NUMERATOR, out);
    }
    return true;
}
