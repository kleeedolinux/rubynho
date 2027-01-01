#include "trace.h"
#include "internal.h"
#include "numeric/small.h"
#include <string.h>

#if !defined(RN_JIT_C11) && (defined(__clang__) || (defined(__GNUC__) && __GNUC__ >= 5))
#define add_overflow __builtin_add_overflow
#define sub_overflow __builtin_sub_overflow
#define mul_overflow __builtin_mul_overflow
#else
static bool add_overflow(int64_t a, int64_t b, int64_t *out)
{
    if (b > 0 ? a > INT64_MAX - b : a < INT64_MIN - b) return true;
    *out = a + b;
    return false;
}

static bool sub_overflow(int64_t a, int64_t b, int64_t *out)
{
    if (b > 0 ? a < INT64_MIN + b : a > INT64_MAX + b) return true;
    *out = a - b;
    return false;
}

static bool mul_overflow(int64_t a, int64_t b, int64_t *out)
{
    /* Divide INT64_MIN only by positive operands. */
    if (a > 0 && (b > INT64_MAX / a || b < INT64_MIN / a)) return true;
    if (a < 0 && (b > 0 ? a < INT64_MIN / b : b < INT64_MAX / a)) return true;
    *out = a * b;
    return false;
}
#endif

/* Fuse a counted loop and optional additive reduction. Only the counter
 * and accumulator may change, so we can hoist the bound and stride. */
static bool counted(const JTrace *t, int64_t *slots, size_t limit, size_t *done)
{
    if (t->nops != 2 && t->nops != 3) return false;
    const JOp guard = t->ops[0], step = t->ops[t->nops - 1];
    const unsigned index = guard.lhs;
    if (guard.op != OP_LT || index >= t->nlocals ||
        step.op != OP_ADD || step.lhs != index || step.rhs >= J_TEMP ||
        t->output[index] != step.dst) return false;

    const bool reduce = t->nops == 3;
    const JOp add = t->ops[1];
    const unsigned acc = add.lhs;
    if (reduce && (add.op != OP_ADD || acc >= t->nlocals || acc == index ||
                   add.rhs != index || t->output[acc] != add.dst)) return false;
    for (unsigned i = 0; i < t->nlocals; ++i) {
        if (!t->output[i]) continue;
        if (i == guard.rhs || i == step.rhs) return false;
        if (i != index && !(reduce && i == acc)) return false;
    }

    const int64_t bound = slots[guard.rhs], stride = slots[step.rhs];
    int64_t value = slots[index], sum = reduce ? slots[acc] : 0;
    size_t n = 0;
    for (; n < limit && value < bound; ++n) {
        int64_t next, total;
        if (add_overflow(value, stride, &next)) break;
        if (reduce) {
            if (add_overflow(sum, value, &total)) break;
            sum = total;
        }
        value = next;
    }
    slots[index] = value;
    if (reduce) slots[acc] = sum;
    *done = n;
    return true;
}

static bool fixed_in_pair(const JTrace *a, const JTrace *b, unsigned slot)
{
    return slot < J_TEMP && (slot >= J_LOCALS || (!a->output[slot] && !b->output[slot]));
}

/* Both paths can use the counter or its transformed value to choose an
 * arm and update the sum. Only hoist inputs left unchanged by both arms.
 * Keep the two bytecode costs distinct, even if one arm is empty. */
static bool filtered_sum(const JTrace *a, const JTrace *b, int64_t *slots,
                         size_t limit, size_t *spent, size_t *done)
{
    if (a->branch != 3 || (a->nops != 4 && a->nops != 5) ||
        (b->nops != 4 && b->nops != 5) || (a->nops == 4 && b->nops == 4))
        return false;
    const JOp guard = a->ops[0], filter = a->ops[1], check = a->ops[2];
    unsigned index = guard.lhs, acc = (a->nops == 5 ? a : b)->ops[3].lhs;
    if (guard.op != OP_LT || index >= a->nlocals || acc >= a->nlocals ||
        acc == index || !fixed_in_pair(a, b, guard.rhs) ||
        (filter.op != OP_MOD && filter.op != OP_AND && filter.op != OP_DIV) ||
        filter.lhs != index || !fixed_in_pair(a, b, filter.rhs) ||
        (check.lhs != filter.dst && check.lhs != index) ||
        !fixed_in_pair(a, b, check.rhs))
        return false;

    const JTrace *paths[2] = {a, b};
    const unsigned stride = a->ops[a->nops - 1].rhs;
    if (!fixed_in_pair(a, b, stride)) return false;
    for (unsigned i = 0; i < a->nlocals; ++i) {
        if (i == index || i == acc || (!a->output[i] && !b->output[i])) continue;
        if (a->output[i] != filter.dst || b->output[i] != filter.dst) return false;
    }
    for (unsigned p = 0; p < 2; ++p) {
        const JTrace *t = paths[p];
        JOp step = t->ops[t->nops - 1];
        if (step.op != OP_ADD || step.lhs != index || step.rhs != stride ||
            t->output[index] != step.dst) return false;
        if (t->nops == 4) {
            if (t->output[acc]) return false;
        } else {
            JOp update = t->ops[3];
            if ((update.op != OP_ADD && update.op != OP_SUB) || update.lhs != acc ||
                t->output[acc] != update.dst ||
                (update.rhs != index && update.rhs != filter.dst &&
                 !fixed_in_pair(a, b, update.rhs)))
                return false;
        }
    }

    const int64_t divisor = slots[filter.rhs], target = slots[check.rhs];
    if (filter.op == OP_MOD && divisor <= 0) return false;
    int64_t value = slots[index], sum = slots[acc], last = 0;
    size_t n = 0;
    for (; n < limit && value < slots[guard.rhs]; ++n) {
        int64_t key = value & divisor;
        if (filter.op == OP_MOD) {
            key = value % divisor;
            if (key < 0) key += divisor;
        } else if (filter.op == OP_DIV) {
            if (!num_divmod_small(OP_DIV, value, divisor, &key)) break;
        }
        int64_t tested = check.lhs == index ? value : key;
        bool matched;
        switch (check.op) {
        case OP_EQ: matched = tested == target; break;
        case OP_NE: matched = tested != target; break;
        case OP_LT: matched = tested < target; break;
        case OP_LE: matched = tested <= target; break;
        case OP_GT: matched = tested > target; break;
        case OP_GE: matched = tested >= target; break;
        default: return false;
        }
        const JTrace *t = matched ? a : b;
        int64_t next, total = sum;
        if (add_overflow(value, slots[stride], &next)) break;
        if (t->nops == 5) {
            JOp update = t->ops[3];
            int64_t term = update.rhs == index ? value :
                           update.rhs == filter.dst ? key : slots[update.rhs];
            if (update.op == OP_ADD ? add_overflow(sum, term, &total)
                                    : sub_overflow(sum, term, &total)) break;
        }
        sum = total;
        value = next;
        last = key;
        *spent += t->cost;
    }
    slots[index] = value;
    slots[acc] = sum;
    if (n)
        for (unsigned i = 0; i < a->nlocals; ++i)
            if (a->output[i] == filter.dst) slots[i] = last;
    *done = n;
    return true;
}

/* Leave an iteration that could trigger collection to the interpreter.
 * It roots both the previous array and the new one on the VM stack at
 * the safe point before SET_LOCAL. Spare cells need no additional quota,
 * but allowing for a full new cell keeps this independent of reuse policy. */
static bool publish_literal(rn_State *L, const JTrace *t, const Array *staged,
                            Array **last)
{
    size_t bytes = sizeof(Array) + staged->len * sizeof(Value);
    if (L->stats.memory_used >= L->gc_threshold ||
        bytes >= L->gc_threshold - L->stats.memory_used ||
        bytes > L->config.memory_limit - L->stats.memory_used ||
        !rn_charge(L, t->literal)) return false;
    Array *fresh = rn_array_copy(L, staged->items, staged->len);
    if (!fresh || !rn_charge(L, t->cost - t->literal)) return false;
    *last = fresh;
    return true;
}

/* A branch switches suffixes on a false internal guard. For a pair of
 * object traces, choose a whole path at the start of each iteration. */
static size_t j_execute(const JTrace *first, const JTrace *other, int64_t *slots,
                        size_t limit, size_t *spent, rn_State *L, Array *array,
                        Array **last)
{
    for (size_t done = 0; done < limit; ++done) {
        const JTrace *t = other && first->objects && (done & 1) ? other : first;
        Value *write = NULL;
        int64_t pending = 0;
        if (last) array->len = 0;
        for (unsigned i = 0; i < t->nops; ++i) {
            const JOp op = t->ops[i];
            const int64_t a = slots[op.lhs];
            const int64_t b = op.op == OP_SET_LOCAL ? 0 : slots[op.rhs];
            bool pass = true;
            switch (op.op) {
            case OP_EQ: pass = a == b; break;
            case OP_NE: pass = a != b; break;
            case OP_LT: pass = a < b; break;
            case OP_LE: pass = a <= b; break;
            case OP_GT: pass = a > b; break;
            case OP_GE: pass = a >= b; break;
            case OP_AND: slots[op.dst] = a & b; break;
            case OP_OR: slots[op.dst] = a | b; break;
            case OP_XOR: slots[op.dst] = a ^ b; break;
            case OP_SET_LOCAL: slots[op.dst] = a; break;
            case OP_ADD: if (add_overflow(a, b, &slots[op.dst])) return done; break;
            case OP_SUB: if (sub_overflow(a, b, &slots[op.dst])) return done; break;
            case OP_MUL: if (mul_overflow(a, b, &slots[op.dst])) return done; break;
            case OP_DIV:
                if (!num_divmod_small(OP_DIV, a, b, &slots[op.dst])) return done;
                break;
            case J_ITEM:
                if (!last || array->len >= array->cap) return done;
                array->items[array->len++] = rn_int(a);
                break;
            case J_LOAD: case J_STORE: {
                if (!array) return done;
                int64_t index = a < 0 ? a + (int64_t)array->len : a;
                if (index < 0 || (uint64_t)index >= array->len) return done;
                Value *item = &array->items[(size_t)index];
                if (item->type != RN_INTEGER) return done;
                if (op.op == J_STORE) {
                    write = item;
                    pending = b;
                } else {
                    slots[op.dst] = item == write ? pending : item->as.i;
                }
                break;
            }
            case OP_MOD:
                if (b <= 0) return done;
                slots[op.dst] = a % b;
                if (slots[op.dst] < 0) slots[op.dst] += b;
                break;
            default: return done;
            }
            if (!pass) {
                if (!other || t->branch != i + 1) return done;
                t = other;
            }
        }
        /* Charge each array lap before publishing its write. An interrupt
         * or a failed guard cannot expose a partially executed iteration. */
        if (array && !last && !rn_charge(L, t->cost)) return done;
        if (write) *write = rn_int(pending);
        if (last && !publish_literal(L, t, array, last)) return done;
        for (unsigned i = 0; i < t->nlocals; ++i)
            if (t->output[i]) slots[i] = slots[t->output[i]];
        if (spent) *spent += t->cost;
    }
    return limit;
}

size_t j_paths(const JTrace *t, const JTrace *other, int64_t *slots,
               size_t limit, size_t *spent)
{
    if (!slots || !spent || !j_valid(t) || !j_valid(other) ||
        !t->branch || t->branch != other->branch ||
        !t->cost || !other->cost || limit > SIZE_MAX / UINT8_MAX ||
        t->nlocals != other->nlocals || t->nconstants != other->nconstants ||
        memcmp(t->local, other->local, t->nlocals * sizeof *t->local) ||
        memcmp(t->constants, other->constants, t->nconstants * sizeof *t->constants) ||
        memcmp(t->ops, other->ops, t->branch * sizeof(JOp))) return 0;
    *spent = 0;
    size_t fused;
    if (filtered_sum(t, other, slots, limit, spent, &fused)) return fused;
    return j_execute(t, other, slots, limit, spent, NULL, NULL, NULL);
}

size_t j_portable(const JTrace *t, int64_t *slots, size_t limit)
{
    if (!slots || !limit || !j_valid(t) || t->branch || t->array) return 0;
    size_t fused;
    if (counted(t, slots, limit, &fused)) return fused;
    return j_execute(t, NULL, slots, limit, NULL, NULL, NULL, NULL);
}

/* Both methods use the same input map but may have distinct operations,
 * output maps and costs. Each iteration commits independently. */
size_t j_alternate(const JTrace *a, const JTrace *b, int64_t *slots, size_t limit)
{
    if (!slots || !j_valid(a) || !j_valid(b) || !a->objects ||
        a->objects != b->objects || !a->cost || !b->cost ||
        a->nlocals != b->nlocals || a->nconstants != b->nconstants ||
        memcmp(a->local, b->local, a->nlocals * sizeof *a->local) ||
        memcmp(a->constants, b->constants, a->nconstants * sizeof *a->constants))
        return 0;
    return j_execute(a, b, slots, limit, NULL, NULL, NULL, NULL);
}

static bool j_fixed(const JTrace *t, unsigned slot)
{
    return slot < J_TEMP && (slot >= J_LOCALS || !t->output[slot]);
}

/* A counted loop can read, update and replace the same integer element.
 * Resolve its slot dependencies once per batch. An invariant bound, step
 * and mask leave just the counter and optional reduction live across laps. */
static bool counted_array(const JTrace *t, int64_t *slots, size_t limit,
                          rn_State *L, Array *array, size_t *done)
{
    if (t->nops < 3 || t->nops > 6) return false;
    const JOp guard = t->ops[0], *step = &t->ops[t->nops - 1];
    if ((guard.op != OP_LT && guard.op != OP_LE) || guard.lhs >= t->nlocals ||
        (step->op != OP_ADD && step->op != OP_SUB) || step->lhs != guard.lhs ||
        t->output[guard.lhs] != step->dst ||
        !j_fixed(t, guard.rhs) || !j_fixed(t, step->rhs)) return false;
    const JOp *p = t->ops + 1;
    const JOp *key = NULL, *load = NULL, *update = NULL, *store = NULL;
    if (p < step && (p->op == OP_MOD || p->op == OP_AND)) key = p++;
    if (p < step && p->op == J_LOAD) load = p++;
    if (p < step && (p->op == OP_ADD || p->op == OP_SUB)) update = p++;
    if (p < step && p->op == J_STORE) store = p++;
    unsigned index = key ? key->dst : guard.lhs;
    if (p != step || (!load && !store) ||
        (key && (key->lhs != guard.lhs || !j_fixed(t, key->rhs))) ||
        (load && load->lhs != index) || (store && store->lhs != index)) return false;

    bool reduce = update && load && update->rhs == load->dst &&
                  update->lhs < t->nlocals && t->output[update->lhs] == update->dst;
    if (update && !reduce &&
        (!load || update->lhs != load->dst || !j_fixed(t, update->rhs))) return false;
    bool write_result = store && update && store->rhs == update->dst;
    bool write_counter = store && store->rhs == guard.lhs;
    if (store && !write_result && !write_counter && !j_fixed(t, store->rhs)) return false;

    int64_t bound = slots[guard.rhs], stride = slots[step->rhs];
    if (guard.op == OP_LE && add_overflow(bound, 1, &bound)) return false;
    if (step->op == OP_SUB && sub_overflow(0, stride, &stride)) return false;
    const int64_t mask = key ? slots[key->rhs] : -1;
    const bool modulo = key && key->op == OP_MOD;
    if (modulo && mask <= 0) return false;
    const int64_t delta = update && !reduce ? slots[update->rhs] : 0;
    const int64_t fill = store && !write_result && !write_counter ? slots[store->rhs] : 0;
    int64_t counter = slots[guard.lhs], result = reduce ? slots[update->lhs] : 0;
    int64_t last_index = 0, last_value = 0;
    const size_t len = array->len;
    Value *items = array->items;
    const bool add = update && update->op == OP_ADD;
    const uint8_t cost = t->cost;
    size_t n = 0;
    for (; n < limit && counter < bound; ++n) {
        int64_t k = counter & mask;
        if (modulo) {
            k = counter % mask;
            if (k < 0) k += mask;
        }
        int64_t offset = k < 0 ? k + (int64_t)len : k;
        if (offset < 0 || (uint64_t)offset >= len) break;
        Value *item = &items[(size_t)offset];
        if (item->type != RN_INTEGER) break;
        int64_t value = item->as.i, next, updated = 0;
        if (update) {
            int64_t a = reduce ? result : value, b = reduce ? value : delta;
            if (add ? add_overflow(a, b, &updated) : sub_overflow(a, b, &updated)) break;
        }
        if (add_overflow(counter, stride, &next) || !rn_charge(L, cost)) break;
        if (store) *item = rn_int(write_result ? updated : write_counter ? counter : fill);
        last_index = k;
        last_value = value;
        result = updated;
        counter = next;
    }
    /* Publish exactly the temporaries from the last completed iteration. */
    if (n) {
        if (key) slots[key->dst] = last_index;
        if (load) slots[load->dst] = last_value;
        if (update) slots[update->dst] = result;
        slots[step->dst] = counter;
        for (unsigned k = 0; k < t->nlocals; ++k)
            if (t->output[k]) slots[k] = slots[t->output[k]];
    }
    *done = n;
    return true;
}

size_t j_array(const JTrace *t, int64_t *slots, size_t limit,
               rn_State *L, Array *array)
{
    if (!slots || !L || !array || !array->items || array->len > array->cap ||
        array->cap > SIZE_MAX / sizeof(Value) || !j_valid(t) ||
        !t->array || t->literal || !t->cost) return 0;
    size_t fused;
    if (counted_array(t, slots, limit, L, array, &fused)) return fused;
    return j_execute(t, NULL, slots, limit, NULL, L, array, NULL);
}

size_t j_literals(const JTrace *t, int64_t *slots, size_t limit,
                  rn_State *L, Array **last)
{
    _Static_assert((int)J_ITEMS <= (int)RN_ARRAY_INLINE, "one cell per literal");
    if (!slots || !L || !last || !j_valid(t) || !t->literal) return 0;
#ifdef RN_GC_STRESS
    /* Every allocation forces a safe point, including a reused cell. */
    return 0;
#endif
    uint64_t available = L->remaining / t->cost;
    if (limit > available) limit = (size_t)available;
    Value items[J_ITEMS];
    Array staged = {.items = items, .cap = J_ITEMS};
    return j_execute(t, NULL, slots, limit, NULL, L, &staged, last);
}
