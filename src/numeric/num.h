#ifndef RN_NUM_H
#define RN_NUM_H
#include "internal.h"
#include <math.h>

/* Base 2^32, least significant limb first. Heap integers never fit in int64_t.
 * For small values num_view returns the same representation in caller storage. */
#define NUM_MAX_LIMBS 32768u
struct BigInt { Obj obj; bool neg; size_t len; uint64_t hash; uint32_t limbs[]; };
typedef struct { bool neg; size_t len; const uint32_t *limbs; } NumView;
NumView num_view(Value v, uint32_t scratch[2]);
BigInt *num_alloc(rn_State *L, size_t capacity);
Value num_finish(BigInt *n, size_t len, bool neg);
static inline bool num_is_int(Value v) { return v.type == RN_INTEGER || v.type == RN_BIGINT; }
static inline uint64_t num_abs(int64_t n) { return n < 0 ? UINT64_C(0) - (uint64_t)n : (uint64_t)n; }

double rn_big_double(const BigInt *n);
static inline double num_double(Value v) {
    if (v.type == RN_BIGINT) return rn_big_double(v.as.big);
    return v.type == RN_INTEGER ? (double)v.as.i : v.as.f;
}
bool num_double_int(rn_State *L, double x, Value *out);
int num_cmp(Value a, Value b);
/* A sign and 19 digits suffice even for INT64_MIN. The text ends at
 * buf + NUM_DECIMAL_BYTES, without a trailing NUL. */
enum { NUM_DECIMAL_BYTES = 20 };
size_t num_decimal(char buf[NUM_DECIMAL_BYTES], int64_t n);
String *num_int_string(rn_State *L, int64_t n, int base);
bool num_big_ops(rn_State *L, Op op, Value a, Value b, Value *out);
bool num_big_div(rn_State *L, Op op, Value a, Value b, Value *out);
bool num_float_ops(rn_State *L, Op op, Value a, Value b, Value *out);
bool num_bits(rn_State *L, Op op, Value a, Value b, Value *out);
bool num_basic_method(RN_METHOD_ARGS);
bool num_extra_method(RN_METHOD_ARGS);
bool num_round_method(RN_METHOD_ARGS);
bool num_sqrt(rn_State *L, Value n, Value *out);
#endif
