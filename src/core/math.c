/* Explicitly select the reentrant log-gamma function where available. */
#if defined(__APPLE__) && !defined(_REENTRANT)
#define _REENTRANT 1
#elif defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE 1
#endif

#include "core.h"
#include "numeric/num.h"
#include <math.h>

typedef struct {
    const char *name;
    double (*fn)(double);
    double lower, upper;
} Unary;

static const Unary unary[] = {
    {"sqrt", sqrt, 0, INFINITY},
    {"cbrt", cbrt, -INFINITY, INFINITY},
    {"sin", sin, -INFINITY, INFINITY},
    {"cos", cos, -INFINITY, INFINITY},
    {"tan", tan, -INFINITY, INFINITY},
    {"asin", asin, -1, 1},
    {"acos", acos, -1, 1},
    {"atan", atan, -INFINITY, INFINITY},
    {"sinh", sinh, -INFINITY, INFINITY},
    {"cosh", cosh, -INFINITY, INFINITY},
    {"tanh", tanh, -INFINITY, INFINITY},
    {"asinh", asinh, -INFINITY, INFINITY},
    {"acosh", acosh, 1, INFINITY},
    {"atanh", atanh, -1, 1},
    {"exp", exp, -INFINITY, INFINITY},
    {"expm1", expm1, -INFINITY, INFINITY},
    {"log1p", log1p, -1, INFINITY},
    {"log2", log2, 0, INFINITY},
    {"log10", log10, 0, INFINITY},
    {"erf", erf, -INFINITY, INFINITY},
    {"erfc", erfc, -INFINITY, INFINITY}
};

/* Keep large Integer logarithms finite even past the Float exponent range.
 * Three leading limbs provide at least 65 significant bits before rounding. */
static double logarithm(Value arg, double x, double (*fn)(double))
{
    if (arg.type != RN_BIGINT || !isinf(x)) return fn(x);
    const BigInt *n = arg.as.big;
    size_t offset = n->len - 3;
    double top = 0;
    for (size_t i = n->len; i > offset;) top = top * 0x1p32 + n->limbs[--i];
    if (fn == log1p) fn = log;
    return fn(top) + (double)offset * 32 * fn(2);
}

static bool math_pair(rn_State *L, Value *out, double n, int i)
{
    Array *a = rn_array(L, 2);
    if (!a || !rn_array_push(L, a, rn_float(n)) || !rn_array_push(L, a, rn_int(i)))
        return false;
    *out = rn_obj(RN_ARRAY, a);
    return true;
}

static bool domain(rn_State *L, const String *name)
{
    return rn_fail(L, RN_RANGE, "Numerical argument is out of domain - %s", name->data);
}

bool rn_core_math(RN_METHOD_ARGS)
{
    (void)block;
    if (recv.type != RN_CLASS || !recv.as.klass->module ||
        !rn_name_is(recv.as.klass->name, "Math")) return false;

    const Unary *method = NULL;
    for (size_t i = 0; i < sizeof unary / sizeof *unary; ++i) {
        if (rn_name_is(name, unary[i].name)) {
            method = &unary[i];
            break;
        }
    }

    int expected = 1;
    if (!method) {
        if (rn_name_is(name, "atan2") || rn_name_is(name, "hypot") ||
            rn_name_is(name, "ldexp")) expected = 2;
        else if (rn_name_is(name, "log")) expected = argc == 2 ? 2 : 1;
        else if (!rn_name_is(name, "gamma") && !rn_name_is(name, "frexp")
#if defined(__APPLE__) || defined(__linux__)
                 && !rn_name_is(name, "lgamma")
#endif
        ) return false;
    }
    if (argc != expected)
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments (given %d, expected %s)",
                       argc, rn_name_is(name, "log") ? "1..2" : expected == 1 ? "1" : "2");

    if (!rn_isnum(argv[0]) || (argc == 2 && !rn_isnum(argv[1])))
        return rn_fail(L, RN_TYPE, "expected numeric argument");
    double x = num_double(argv[0]), y = argc == 2 ? num_double(argv[1]) : 0, z;

    if (method) {
        if (x < method->lower || x > method->upper) return domain(L, name);
        z = method->fn == log1p || method->fn == log2 || method->fn == log10
          ? logarithm(argv[0], x, method->fn) : method->fn(x);
        if (x == 0 && rn_name_is(name, "sqrt")) z = 0;
    } else if (rn_name_is(name, "log")) {
        if (x < 0 || y < 0) return domain(L, name);
        if (argc == 1) z = logarithm(argv[0], x, log);
        else if (x == 0) z = y == 0 ? NAN : -INFINITY;
        else if (y == 0) z = -0.0;
        else if (y == 1) z = NAN;
        else if (argv[1].type == RN_FLOAT && isinf(y) &&
                 (argv[0].type != RN_FLOAT || isfinite(x))) z = 0.0;
        else z = logarithm(argv[0], x, log) / logarithm(argv[1], y, log);
    } else if (rn_name_is(name, "atan2")) z = atan2(x, y);
    else if (rn_name_is(name, "hypot")) z = hypot(x, y);
    else if (rn_name_is(name, "ldexp")) {
        y = trunc(y);
        if (!isfinite(y) || y < INT_MIN || y > INT_MAX)
            return rn_fail(L, RN_RANGE, "exponent out of range");
        z = ldexp(x, (int)y);
    } else if (rn_name_is(name, "frexp")) {
        int exponent = 0;
        z = isfinite(x) ? frexp(x, &exponent) : x;
        return math_pair(L, out, z, exponent);
#if defined(__APPLE__) || defined(__linux__)
    } else if (rn_name_is(name, "lgamma")) {
        if (x == -INFINITY) return domain(L, name);
        if (x == 0) return math_pair(L, out, INFINITY, signbit(x) ? -1 : 1);
        if (x < 0 && x == trunc(x)) return math_pair(L, out, INFINITY, 1);
        int sign = 1;
        z = lgamma_r(x, &sign);
        return math_pair(L, out, z, sign);
#endif
    } else {
        if (x < 0 && trunc(x) == x) return domain(L, name);
        if (x >= 1 && x <= 23 && trunc(x) == x) {
            /* The first 23 integer results are exactly representable. */
            z = 1;
            for (int i = 2; i < (int)x; ++i) z *= i;
        } else z = x == 0 ? copysign(INFINITY, x) : tgamma(x);
    }
    *out = rn_float(z);
    return true;
}
