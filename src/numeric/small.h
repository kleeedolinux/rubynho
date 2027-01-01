#ifndef RN_NUM_SMALL_H
#define RN_NUM_SMALL_H

#include "internal.h"

/* C truncates toward zero. Ruby rounds the quotient down and gives a
 * nonzero remainder the divisor's sign. Guard both / and % before either
 * expression, including the one signed quotient that needs a big integer. */
static inline bool num_divmod_small(Op op, int64_t x, int64_t y, int64_t *out)
{
    if (!y) return false;
    if (x == INT64_MIN && y == -1) {
        if (op == OP_DIV) return false;
        *out = 0;
        return true;
    }
    int64_t r = x % y;
    bool adjust = r && (r < 0) != (y < 0);
    if (op == OP_DIV) *out = x / y - adjust;
    else *out = adjust ? r + y : r;
    return true;
}

/* False means the VM needs a slow path. Preserve both original operands
 * on overflow so they can be promoted without any loss of precision. */
static inline bool num_small(Op op, int64_t x, int64_t y, Value *out)
{
    int64_t n;
    switch (op) {
#if defined(__clang__) || (defined(__GNUC__) && __GNUC__ >= 5)
    case OP_ADD: if (__builtin_add_overflow(x, y, &n)) return false; break;
    case OP_SUB: if (__builtin_sub_overflow(x, y, &n)) return false; break;
    case OP_MUL: if (__builtin_mul_overflow(x, y, &n)) return false; break;
#else
    case OP_ADD:
        if ((y > 0 && x > INT64_MAX-y) || (y < 0 && x < INT64_MIN-y)) return false;
        n = x + y;
        break;
    case OP_SUB:
        if ((y > 0 && x < INT64_MIN+y) || (y < 0 && x > INT64_MAX+y)) return false;
        n = x - y;
        break;
    case OP_MUL:
        if (x > 0 ? y > INT64_MAX / x || y < INT64_MIN / x :
            x < 0 && (y > 0 ? x < INT64_MIN / y : y < INT64_MAX / x)) return false;
        n = x * y;
        break;
#endif
    case OP_DIV: case OP_MOD:
        if (!num_divmod_small(op, x, y, &n)) return false;
        break;
    case OP_CASE_EQ:
    case OP_EQ: *out = rn_bool(x == y); return true;
    case OP_NE: *out = rn_bool(x != y); return true;
    case OP_LT: *out = rn_bool(x < y); return true;
    case OP_GT: *out = rn_bool(x > y); return true;
    case OP_LE: *out = rn_bool(x <= y); return true;
    case OP_GE: *out = rn_bool(x >= y); return true;
    case OP_CMP: n = (x > y) - (x < y); break;
    default: return false;
    }
    *out = rn_int(n);
    return true;
}
#endif
