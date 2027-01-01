#ifndef RN_CORE_SEQUENCE_H
#define RN_CORE_SEQUENCE_H
#include "core.h"

typedef enum {
    EACH, EACH_INDEX, EACH_KEY, EACH_VALUE, WITH_INDEX, WITH_OBJECT, REVERSE,
    MAP, FILTER_MAP, FLAT_MAP, SELECT, REJECT, GROUP_BY, PARTITION,
    FIND, RFIND, INDEX, RINDEX, ANY, ALL, NONE, ONE, COUNT, SUM, REDUCE,
    MIN, MAX, MIN_BY, MAX_BY, MINMAX, MINMAX_BY, SLICE, CONS, TAKE, DROP, TAKE_WHILE, DROP_WHILE, TO_A, TALLY,
    SORT, SORT_BY
} Action;

typedef struct {
    Value receiver, stride, offset, parameter;
    Array *walk;
    Action op, mode;
    size_t index;
    bool reverse, with_index;
} Cursor;

/* One traced array per active string cursor, independent of range length.
 * Internal iteration roots it on the stack, external iteration on its owner. */
enum { WALK_NEXT, WALK_END, WALK_STOP, WALK_WINDOW, WALK_PEEK, WALK_COUNT };
Array *rn_str_walk(rn_State *L, const Range *range);
bool rn_str_advance(rn_State *L, const Range *range, Array *walk, Value *item);
bool rn_seq_order(rn_State *L, Cursor c, Value block, size_t limit, Value *out);
bool rn_seq_prepare(rn_State *L, Cursor *c);
bool rn_seq_advance(rn_State *L, Cursor *c, Value *item);
bool rn_seq_new(rn_State *L, Value source, Value stride, Action mode, Value *out);
bool rn_seq_method(RN_METHOD_ARGS, Cursor c);
#endif
