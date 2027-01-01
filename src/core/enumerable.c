#include "sequence.h"
#include "numeric/num.h"
#include "collections/local.h"
#include "string/str.h"

/* Resolve once, outside the loop. A collection can be changed by the block,
 * so only the receiver and an index survive an iteration, never a pointer
 * into a resizable backing store. */
typedef struct { const char *name; Action action; } Method;

static const Method methods[] = {
    {"each", EACH}, {"each_with_index", WITH_INDEX}, {"each_with_object", WITH_OBJECT},
    {"map", MAP}, {"collect", MAP}, {"filter_map", FILTER_MAP},
    {"flat_map", FLAT_MAP}, {"collect_concat", FLAT_MAP},
    {"select", SELECT}, {"filter", SELECT}, {"find_all", SELECT}, {"reject", REJECT},
    {"find", FIND}, {"detect", FIND}, {"rfind", RFIND}, {"find_index", INDEX},
    {"group_by", GROUP_BY}, {"partition", PARTITION}, {"tally", TALLY},
    {"any?", ANY}, {"all?", ALL}, {"none?", NONE}, {"one?", ONE},
    {"count", COUNT}, {"sum", SUM}, {"reduce", REDUCE}, {"inject", REDUCE},
    {"min", MIN}, {"max", MAX}, {"min_by", MIN_BY}, {"max_by", MAX_BY},
    {"minmax", MINMAX}, {"minmax_by", MINMAX_BY},
    {"each_cons", CONS}, {"each_slice", SLICE},
    {"take", TAKE}, {"drop", DROP}, {"take_while", TAKE_WHILE},
    {"drop_while", DROP_WHILE}, {"to_a", TO_A}, {"entries", TO_A},
    {"reverse_each", REVERSE}, {"sort", SORT}, {"sort_by", SORT_BY}
};

static bool lookup(Value recv, String *name, Action *op)
{
    if (recv.type == RN_ARRAY) {
        if (rn_name_is(name, "each_index")) { *op = EACH_INDEX; return true; }
        if (rn_name_is(name, "index")) { *op = INDEX; return true; }
        if (rn_name_is(name, "rindex")) { *op = RINDEX; return true; }
    }
    if (recv.type == RN_HASH) {
        if (rn_name_is(name, "each_pair")) { *op = EACH; return true; }
        if (rn_name_is(name, "each_key")) { *op = EACH_KEY; return true; }
        if (rn_name_is(name, "each_value")) { *op = EACH_VALUE; return true; }
    }
    for (size_t i = 0; i < sizeof methods / sizeof *methods; ++i) {
        if (rn_name_is(name, methods[i].name)) {
            *op = methods[i].action;
            return true;
        }
    }
    return false;
}

static bool pair(rn_State *L, Value a, Value b, Value *out)
{
    Array *p = rn_array(L, 2);
    if (!p) return false;
    p->items[0] = a;
    p->items[1] = b;
    p->len = 2;
    *out = rn_obj(RN_ARRAY, p);
    return true;
}

static bool grouped(rn_State *L, Hash *table, Value key, Value item, bool tally)
{
    size_t i;
    if (!col_lookup(L, table, key, &i)) return false;
    Value v = i == SIZE_MAX ? rn_nil() : table->entries[i].value;
    if (tally) {
        if (v.type == RN_NIL) v = rn_int(0);
        if (!rn_binary(L, OP_ADD, v, rn_int(1), &v)) return false;
        return rn_hash_set(L, table, key, v);
    }
    if (v.type == RN_NIL) {
        v = rn_obj(RN_ARRAY, rn_array(L, 0));
        if (L->status != RN_OK || !rn_hash_set(L, table, key, v)) return false;
    }
    return rn_array_push(L, v.as.array, item);
}

static bool append_all(rn_State *L, Array *a, Value v)
{
    if (v.type != RN_ARRAY) return rn_array_push(L, a, v);
    Array *src = v.as.array;
    if (!rn_charge(L, src->len)) return false;
    for (size_t i = 0; i < src->len; ++i)
        if (!rn_array_push(L, a, src->items[i])) return false;
    return true;
}

static bool start_cursor(rn_State *L, Cursor *c)
{
    if (c->receiver.type != RN_RANGE_VALUE) return true;
    return rn_seq_prepare(L, c) && (!c->walk || rn_push(L, rn_obj(RN_ARRAY, c->walk)));
}

static bool extrema(rn_State *L, Cursor c, int argc, Value block, Value *out)
{
    bool by = c.op == MIN_BY || c.op == MAX_BY || c.op == MINMAX_BY;
    bool both = c.op == MINMAX || c.op == MINMAX_BY;
    if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
    if (by && block.type == RN_NIL)
        return rn_fail(L, RN_RUNTIME, "enumeration requires a block");
    if (!start_cursor(L, &c)) return false;
    Value *item = L->stack + L->top;
    for (int i = 0; i < 6; ++i) if (!rn_push(L, rn_nil())) return false;
    Value *key = item + 1, *results = item + 2, *keys = item + 4;
    bool seeded = false;
    while (rn_seq_advance(L, &c, item)) {
        *key = *item;
        if (by) {
            if (c.with_index) {
                Value index = rn_int((int64_t)(c.reverse ? c.index : c.index - 1));
                if (!rn_binary(L, OP_ADD, index, c.offset, key)) return false;
            }
            if (!rn_call_proc(L, block, c.with_index ? 2 : 1, item, key)) return false;
        }
        for (int i = 0; i < (both ? 2 : 1); ++i) {
            if (seeded) {
                Value cmp;
                if (by || block.type == RN_NIL) {
                    if (!rn_binary(L, OP_CMP, *key, keys[i], &cmp)) return false;
                } else {
                    Value args[] = {*key, keys[i]};
                    if (!rn_call_proc(L, block, 2, args, &cmp)) return false;
                }
                if (!rn_isnum(cmp)) return rn_fail(L, RN_ARGUMENT, "invalid comparison");
                bool max = i == 1 || c.op == MAX || c.op == MAX_BY;
                if (num_cmp(cmp, rn_int(0)) != (max ? 1 : -1)) continue;
            }
            results[i] = *item;
            keys[i] = *key;
        }
        seeded = true;
        if (!(c.index & 255u)) rn_safepoint(L);
    }
    if (L->status != RN_OK) return false;
    if (both) return pair(L, results[0], results[1], out);
    *out = results[0];
    return true;
}

/* The result, current item and block result are traced even
 * when the block clears its own collection and asks for a full GC. */
static bool run(rn_State *L, Cursor c, int argc, const Value *argv, Value block, Value *out)
{
    Action op = c.op;
    if (op == SORT || op == SORT_BY) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        return start_cursor(L, &c) && rn_seq_order(L, c, block, 0, out);
    }
    if (op >= MIN && op <= MINMAX_BY) {
        if (!argc || op == MINMAX || op == MINMAX_BY)
            return extrema(L, c, argc, block, out);
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected at most one count");
        if (argv[0].type == RN_NIL) return extrema(L, c, 0, block, out);
        int64_t limit;
        if (!rn_str_as_long(L, argv[0], &limit)) return false;
        if (limit < 0 || (uint64_t)limit > SIZE_MAX / sizeof(Value) / 4)
            return rn_fail(L, RN_ARGUMENT, "invalid selection count");
        if (limit && !start_cursor(L, &c)) return false;
        return rn_seq_order(L, c, block, (size_t)limit, out);
    }
    bool has_block = block.type != RN_NIL;
    bool hash_filter = c.receiver.type == RN_HASH && c.mode == op && (op == SELECT || op == REJECT);
    Value arg = argc ? argv[0] : rn_nil();
    bool symbol = op == REDUCE && argc && argv[argc-1].type == RN_SYMBOL && !has_block;
    bool seeded = op == REDUCE && argc > (int)symbol;
    bool pattern = op == ANY || op == ALL || op == NONE || op == ONE;
    bool search = op == INDEX || op == RINDEX || op == COUNT;
    if (op == TAKE || op == DROP || op == WITH_OBJECT) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        if (op != WITH_OBJECT) {
            if (arg.type != RN_INTEGER) return rn_fail(L, RN_TYPE, "expected Integer");
            if (arg.as.i < 0) return rn_fail(L, RN_ARGUMENT, "negative count");
        }
    } else if (argc > (op == REDUCE ? 1 + (int)symbol : (int)(op == SUM || pattern || search))) {
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments for enumeration");
    }
    if (!has_block && !pattern && !symbol && !(search && argc) && op != COUNT &&
        op != SUM && op != TO_A && op != TALLY &&
        op != TAKE && op != DROP)
        return rn_fail(L, RN_RUNTIME, "enumeration requires a block");
    if ((op != TAKE || arg.as.i) && !start_cursor(L, &c)) return false;

    Value initial = rn_nil();
    if (hash_filter || op == GROUP_BY || op == TALLY) {
        initial = rn_obj(RN_HASH, rn_hash(L));
    } else if (op == PARTITION) {
        Array *yes = rn_array(L, 0), *no = rn_array(L, 0);
        if (!yes || !no || !pair(L, rn_obj(RN_ARRAY, yes), rn_obj(RN_ARRAY, no), &initial))
            return false;
    } else if (op == MAP || op == FILTER_MAP || op == FLAT_MAP || op == SELECT ||
               op == REJECT || op == TO_A || op == TAKE || op == DROP ||
               op == TAKE_WHILE || op == DROP_WHILE) {
        size_t n = (op == MAP || op == TO_A) && c.receiver.type == RN_ARRAY
                 ? c.receiver.as.array->len : 0;
        initial = rn_obj(RN_ARRAY, rn_array(L, n));
    } else if (op == COUNT) initial = rn_int(0);
    else if (op == SUM) initial = argc ? arg : rn_int(0);
    else if (seeded || op == WITH_OBJECT) initial = arg;
    else if (pattern) initial = rn_bool(op == ALL || op == NONE);
    else if (op == EACH || op == EACH_INDEX || op == EACH_KEY || op == EACH_VALUE ||
             op == REVERSE || op == WITH_INDEX) {
        initial = c.receiver;
        if (c.walk && c.receiver.as.range->upto) initial = c.receiver.as.range->start;
    }
    if (L->status != RN_OK) return false;

    Value *acc = L->stack + L->top;
    if (!rn_push(L, initial) || !rn_push(L, rn_nil()) || !rn_push(L, rn_nil())) return false;
    Value *item = acc + 1, *test = acc + 2;
    bool dropping = op == DROP_WHILE;
    while ((op != TAKE || acc->as.array->len < (uint64_t)arg.as.i) && rn_seq_advance(L, &c, item)) {
        if (c.walk && L->stats.memory_used >= L->gc_threshold) rn_safepoint(L);
        *test = *item;
        Value index = rn_int((int64_t)(c.reverse ? c.index : c.index - 1));
        if (op == REDUCE) {
            if (!seeded) { *acc = *item; seeded = true; continue; }
            if (symbol) {
                if (!rn_send(L, *acc, argv[argc-1].as.str, 1, item, rn_nil(), acc))
                    return false;
            } else if (!rn_call_proc(L, block, 2, acc, acc)) return false;
            continue;
        }
        if (hash_filter) {
            /* Hash#select and #reject yield two separate arguments. */
            if (!rn_call_proc(L, block, 2, item->as.array->items, test)) return false;
        } else if (argc && (pattern || search)) {
            if (!rn_binary(L, pattern ? OP_CASE_EQ : OP_EQ, arg, *item, test)) return false;
        } else if (has_block && op != TAKE && op != DROP && op != TO_A &&
                   op != TALLY && (op != DROP_WHILE || dropping)) {
            int n = 1;
            if (op == WITH_INDEX || c.with_index) {
                if (!rn_binary(L, OP_ADD, index, c.offset, test)) return false;
                n = 2;
            } else if (op == WITH_OBJECT) {
                *test = arg;
                n = 2;
            }
            if (!rn_call_proc(L, block, n, item, test)) return false;
        }
        bool yes = rn_truthy(*test);
        if (op == FIND || op == RFIND || op == INDEX || op == RINDEX) {
            if (yes) { *acc = search ? index : *item; break; }
        } else if (op == ONE) {
            if (yes && acc->as.boolean) { *acc = rn_bool(false); break; }
            if (yes) *acc = rn_bool(true);
        } else if (pattern) {
            if (yes != (op == ALL)) { *acc = rn_bool(op == ANY); break; }
        } else if (op == SUM) {
            if (!rn_binary(L, OP_ADD, *acc, *test, acc)) return false;
        } else if (op == COUNT) {
            if ((!argc && !has_block) || yes) ++acc->as.i;
        } else if (op == GROUP_BY || op == TALLY) {
            if (!grouped(L, acc->as.hash, *test, *item, op == TALLY)) return false;
        } else if (op == PARTITION) {
            if (!rn_array_push(L, acc->as.array->items[!yes].as.array, *item)) return false;
        } else if (op == FLAT_MAP) {
            if (!append_all(L, acc->as.array, *test)) return false;
        } else if (op == MAP || op == FILTER_MAP) {
            if ((op == MAP || yes) && !rn_array_push(L, acc->as.array, *test)) return false;
        } else if (op == SELECT || op == REJECT) {
            if (yes != (op == SELECT)) continue;
            if (hash_filter) {
                Array *p = item->as.array;
                if (p->len != 2) return rn_fail(L, RN_ARGUMENT, "invalid hash entry");
                if (!rn_hash_set(L, acc->as.hash, p->items[0], p->items[1])) return false;
            } else {
                /* Ruby's Array#select reads the slot again after yielding.
                 * Clearing the array during the callback makes it nil. */
                Value keep = op == SELECT && c.mode == SELECT && c.receiver.type == RN_ARRAY
                           ? rn_array_get(c.receiver.as.array, index.as.i) : *item;
                if (!rn_array_push(L, acc->as.array, keep)) return false;
            }
        } else if (op == TO_A || op == TAKE || op == DROP || op == TAKE_WHILE || op == DROP_WHILE) {
            if (op == TAKE_WHILE && !yes) break;
            if ((op == DROP && index.as.i < arg.as.i) || (dropping && yes)) continue;
            dropping = false;
            if (!rn_array_push(L, acc->as.array, *item)) return false;
        }
        if (!has_block && !(c.index & 255u)) rn_safepoint(L);
    }
    *out = *acc;
    return L->status == RN_OK;
}

bool rn_core_enumerable(RN_METHOD_ARGS)
{
    Cursor c = {.receiver = recv, .offset = rn_int(0)};
    bool enumerator = recv.type == RN_OBJECT;
    if (enumerator) {
        if (recv.as.instance->klass != L->enumerator_class ||
            recv.as.obj->size != sizeof(Enumerator)) return false;
        Enumerator *e = (Enumerator *)recv.as.instance;
        c.receiver = e->source;
        c.stride = e->stride;
        c.mode = (Action)e->method;
        c.reverse = c.mode == REVERSE;
        c.parameter = e->parameter;
        if (rn_seq_method(L, recv, name, argc, argv, block, out, c)) return true;
        if (L->status != RN_OK) return false;
        if (rn_name_is(name, "first")) {
            if (!argc) {
                *out = rn_nil();
                if (!rn_seq_prepare(L, &c)) return false;
                if (!rn_seq_advance(L, &c, out)) *out = rn_nil();
                return L->status == RN_OK;
            }
            c.op = TAKE;
        } else if (rn_name_is(name, "with_index")) {
            if (argc > 1) return rn_fail(L, RN_ARGUMENT, "expected at most one offset");
            if (argc && !num_is_int(argv[0])) return rn_fail(L, RN_TYPE, "expected integer offset");
            if (argc) c.offset = argv[0];
            argc = 0;
            c.op = WITH_INDEX;
        } else if (!lookup(recv, name, &c.op)) return false;
        if ((c.op == WITH_INDEX || c.op == EACH) && block.type == RN_PROC) {
            c.with_index = c.op == WITH_INDEX;
            c.op = (c.mode == SLICE || c.mode == CONS || c.mode == WITH_INDEX)
                 ? EACH : c.mode;
            if ((c.op == MIN_BY || c.op == MAX_BY) && c.parameter.type != RN_NIL) {
                argc = 1;
                argv = &e->parameter;
            }
        }
    } else {
        if (!lookup(recv, name, &c.op)) return false;
        c.mode = c.op;
    }
    if (argc == 1 && block.type == RN_NIL && (c.op == MIN_BY || c.op == MAX_BY)) {
        if (!rn_seq_new(L, c.receiver, c.stride, c.op, out)) return false;
        ((Enumerator *)out->as.instance)->parameter = argv[0];
        return true;
    }
    bool window = c.op == SLICE || c.op == CONS;
    if (window || (c.op == WITH_INDEX && block.type == RN_NIL)) {
        if (argc != (int)window) return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
        if (window) {
            if (argv[0].type != RN_INTEGER) return rn_fail(L, RN_TYPE, "expected an Integer");
            if (argv[0].as.i <= 0) return rn_fail(L, RN_ARGUMENT, "window must be positive");
        }
        c.mode = c.op;
        c.parameter = window ? argv[0] : c.offset;
        if (block.type == RN_NIL) {
            if (!rn_seq_new(L, c.receiver, c.stride, c.op, out)) return false;
            Enumerator *e = (Enumerator *)out->as.instance;
            e->parameter = c.parameter;
            return true;
        }
        argc = 0;
        c.op = EACH;
    } else if (!enumerator && c.op == WITH_INDEX) c.mode = EACH;
    if (!argc && block.type == RN_NIL &&
        ((c.op == REVERSE && c.receiver.type == RN_RANGE_VALUE && rn_isstr(c.receiver.as.range->start)) ||
         (c.op <= RINDEX && c.op != WITH_OBJECT && c.op != RINDEX &&
          c.op != RFIND && c.op != REVERSE && c.op != WITH_INDEX) ||
         c.op == MIN_BY || c.op == MAX_BY || c.op == MINMAX_BY || c.op == SORT_BY ||
         c.op == TAKE_WHILE || c.op == DROP_WHILE)) {
        if (enumerator && c.op == EACH) { *out = recv; return true; }
        return rn_seq_new(L, c.receiver, c.stride, c.op, out);
    }
    if (c.op == TO_A && recv.type == RN_ARRAY && rn_name_is(name, "to_a")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        *out = recv;
        return true;
    }
    c.reverse = c.reverse || c.op == RFIND || c.op == RINDEX || c.op == REVERSE;
    if (c.reverse) {
        if (c.receiver.type == RN_ARRAY) c.index = c.receiver.as.array->len;
        if (c.receiver.type == RN_HASH) c.index = c.receiver.as.hash->len;
    }
    size_t top = L->top;
    bool ok = run(L, c, argc, argv, block, out);
    if (ok && enumerator && (window || c.op == REVERSE)) *out = recv;
    L->top = top;
    return ok;
}
