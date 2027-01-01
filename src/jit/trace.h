#ifndef RN_TRACE_H
#define RN_TRACE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "bytecode.h"

enum { J_LOCALS=8, J_CONST=8, J_TEMP=16, J_SLOTS=32, J_MAX_OPS=24, J_CODE=2048 };
/* Portable-only indexing. lhs is the index and rhs the staged store value.
 * The receiver is held separately, never passed as an integer to machine code. */
enum { J_ITEMS = 8, J_ITEM = 253, J_LOAD = 254, J_STORE = 255 };
typedef struct {
    uint8_t op, dst, lhs, rhs;
} JOp;
typedef struct {
    uint8_t nlocals, nconstants, nops;
    uint8_t branch; /* one-based comparison selecting a second path, or zero */
    uint8_t array;  /* one-based array local slot, or zero */
    uint8_t objects; /* Bit i excludes local i from all integer operations. */
    uint8_t cost;   /* bytecodes executed per committed lap of this path */
    uint8_t literal; /* bytecodes through OP_ARRAY, or zero for an existing array */
    uint32_t local[J_LOCALS];
    int64_t constants[J_CONST];
    JOp ops[J_MAX_OPS];
    uint8_t output[J_LOCALS]; /* zero for unchanged, or temp slot >= J_TEMP */
} JTrace;
/* Slots 0..7 mapped int64 locals, 8..15 immutable int64 constants,
 * 16..31 temps. For each iteration, perform ops in order. OP_ADD,
 * OP_SUB, OP_MUL checked int64_t arithmetic into temp dst, OP_AND,
 * OP_OR, OP_XOR bitwise operations into temp dst, OP_SET_LOCAL
 * copies lhs into temp dst. Portable traces support checked signed OP_DIV
 * and OP_MOD with guards for both divisor signs. A false comparison exits unless it
 * selects another path.
 * If any guard or overflow aborts, do not commit the current iteration.
 * Otherwise copy slot[output[i]] -> slot[i] for each output[i]!=0,
 * repeat until limit reached (0 means do nothing). Return committed count. */
typedef size_t (*JEntry)(int64_t *slots, size_t limit);
size_t j_portable(const JTrace *trace, int64_t *slots, size_t limit);
size_t j_alternate(const JTrace *first, const JTrace *second,
                   int64_t *slots, size_t limit);
size_t j_paths(const JTrace *trace, const JTrace *other, int64_t *slots,
               size_t limit, size_t *spent);
struct rn_State;
struct Array;
size_t j_array(const JTrace *trace, int64_t *slots, size_t limit,
               struct rn_State *L, struct Array *array);
size_t j_literals(const JTrace *trace, int64_t *slots, size_t limit,
                  struct rn_State *L, struct Array **last);
bool j_valid(const JTrace *trace);
size_t j_arm64(const JTrace *trace, uint8_t code[J_CODE]);
size_t j_x64(const JTrace *trace, uint8_t code[J_CODE]);
typedef struct { JEntry entry; void *mem; size_t size; } JNative;
size_t j_page_size(void);
bool j_native(JNative *out, const JTrace *trace);
void j_release(JNative *native);
#endif
