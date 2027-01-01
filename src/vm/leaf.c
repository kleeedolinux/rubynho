#include "vm.h"
#include "numeric/small.h"
#include "object/cache.h"

enum { LEAF_NONE, LEAF_READ, LEAF_WRITE, LEAF_BINARY, LEAF_UPDATES };
enum { MAX_UPDATES = 4 };

static bool field_key(const Function *fn, const Insn *op)
{
    if (op->a >= fn->const_count) return false;
    Value key = fn->constants[op->a];
    return key.type == RN_SYMBOL && key.as.str && key.as.str->frozen &&
           key.as.str->len < 64;
}

static bool leaf_input(const Function *fn, const Insn *op)
{
    switch (op->op) {
    case OP_SELF: case OP_NIL: case OP_TRUE: case OP_FALSE: return true;
    case OP_CONST:
        /* String constants require a new mutable copy on every load. */
        return op->a < fn->const_count && fn->constants[op->a].type != RN_STRING;
    case OP_GET_LOCAL: return op->a < fn->arity;
    case OP_GET_IVAR: return field_key(fn, op);
    default: return false;
    }
}

static bool leaf_expression(const Function *fn, const Insn *ops)
{
    if (!leaf_input(fn, ops) || !leaf_input(fn, ops + 1)) return false;
    switch (ops[2].op) {
    case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD:
    case OP_EQ: case OP_NE: case OP_LT: case OP_LE: case OP_GT: case OP_GE:
    case OP_CMP: return true;
    default: return false;
    }
}

/* Classify a fixed, allocation-free bytecode sequence once per cold site.
 * The original function stays immutable and is still used on every miss. */
static unsigned leaf_plan(const Function *fn)
{
    const Insn *ops = fn->code;
    size_t n = fn->count;
    if (!ops || (fn->const_count && !fn->constants) || n < 2 || n > MAX_UPDATES * 5 ||
        ops[n - 1].op != OP_RETURN || fn->block || fn->captures || fn->has_rest ||
        fn->keywords || fn->reject_keywords || fn->keyword_required || fn->post_count ||
        fn->locals != fn->arity || fn->min_arity != fn->arity || fn->arity > UINT16_MAX)
        return LEAF_NONE;
    for (size_t i = 0; i < n; ++i)
        if (ops[i].flags || ops[i].b) return LEAF_NONE;
    if (n == 2 && leaf_input(fn, ops)) return LEAF_READ;
    if (n == 3 && leaf_input(fn, ops) && ops[1].op == OP_SET_IVAR &&
        field_key(fn, ops + 1)) return LEAF_WRITE;
    if (n == 4 && leaf_expression(fn, ops)) return LEAF_BINARY;
    if (n % 5) return LEAF_NONE;
    for (size_t i = 0; i < n; i += 5) {
        if (!leaf_expression(fn, ops + i) || ops[i + 3].op != OP_SET_IVAR ||
            !field_key(fn, ops + i + 3) || (i + 5 < n && ops[i + 4].op != OP_POP))
            return LEAF_NONE;
    }
    return LEAF_UPDATES;
}

/* Only the unmetered name cache can supply a method. The original call
 * may have collected or changed the method tables, so consult it again. */
void rn_site_fill(rn_State *L, const Function *fn, size_t pc,
                  const Class *klass, const String *name)
{
    const DispatchEntry *e = &L->dispatch[name->hash % (sizeof L->dispatch / sizeof *e)];
    if (pc > UINT32_MAX || e->klass != klass || e->name != name || !e->owner) return;
    if (rn_site_lookup(L, fn, pc, klass, name)) return;
    CallSite site = {.fn = fn, .pc = (uint32_t)pc, .entry = *e};
    Value method = e->method;
    if (method.type == RN_FUNCTION && method.as.fn) {
        site.plan = (uint8_t)leaf_plan(method.as.fn);
        site.arity = (uint16_t)method.as.fn->arity;
        site.peak = site.plan == LEAF_UPDATES || site.plan == LEAF_BINARY ? 2 : 1;
    } else if ((method.type != RN_SYMBOL && method.type != RN_STRING) || !method.as.str) {
        return;
    }
    CallSite *pair = rn_site_pair(L, fn, pc);
    CallSite *at = pair;
    for (unsigned probe = 1; probe < RN_SITE_PROBES && at[1].fn; ++probe) {
        at = rn_site_next(L, at);
        if (!at[1].fn) pair = at;
    }
    pair[1] = pair[0];
    pair[0] = site;
}

typedef struct { Value *slot; Value value; } Pending;

/* No allocation or callback may occur between finding a field and
 * publishing it. Later reads observe the most recent staged assignment. */
static const Value *leaf_load(rn_State *L, const Function *fn, const Insn *op,
                              const Value *receiver, const Pending *writes, size_t n)
{
    switch (op->op) {
    case OP_SELF: return receiver;
    case OP_CONST: return &fn->constants[op->a];
    case OP_GET_LOCAL: return receiver + 1 + op->a;
    case OP_GET_IVAR: {
        Value *slot = rn_shape_slot(L, *receiver, fn->constants[op->a].as.str);
        if (!slot) return NULL;
        while (n) {
            --n;
            if (slot == writes[n].slot) return &writes[n].value;
        }
        return slot;
    }
    case OP_TRUE: case OP_FALSE: case OP_NIL: {
        static const Value literals[] = {
            [OP_TRUE] = {.type = RN_BOOL, .as.boolean = true},
            [OP_FALSE] = {.type = RN_BOOL, .as.boolean = false},
            [OP_NIL] = {.type = RN_NIL}
        };
        return &literals[op->op];
    }
    default: return NULL;
    }
}

static bool leaf_interrupt(rn_State *L, Function *fn, size_t pc)
{
    Frame interrupted = {.fn = fn, .line = fn->code[pc].line, .prev = L->frame};
    L->frame = &interrupted;
    L->remaining -= pc;
    L->stats.instructions += pc;
    rn_fail(L, RN_LIMIT, "execution interrupted");
    L->frame = interrupted.prev;
    return false;
}

/* False with RN_OK falls back to the ordinary invocation. Check the whole
 * operation before any write, including stack space for the original frame.
 * The caller guards exact arity and an ordinary instance receiver. */
bool rn_vm_leaf(rn_State *L, const CallSite *site, const Value *receiver, Value *out)
{
    Function *fn = site->entry.method.as.fn;
    const Insn *ops = fn->code;
    size_t count = fn->count;
    if (L->depth >= L->config.call_limit || L->remaining < count ||
        L->stats.memory_used >= L->gc_threshold ||
        (size_t)site->arity + site->peak > RN_STACK_MAX - L->top) return false;
    Pending writes[MAX_UPDATES];
    Value result = rn_nil();
    if (site->plan == LEAF_READ || site->plan == LEAF_WRITE) {
        const Value *value = leaf_load(L, fn, ops, receiver, NULL, 0);
        if (!value) return false;
        result = *value;
        if (site->plan == LEAF_WRITE) {
            Value *slot = rn_shape_slot(L, *receiver, fn->constants[ops[1].a].as.str);
            if (!slot) return false;
            writes[0] = (Pending){slot, result};
        }
    } else {
        for (size_t i = 0; i < count; i += 5) {
            const Insn *p = ops + i;
            const Value *x = leaf_load(L, fn, p, receiver, writes, i / 5);
            if (!x || x->type != RN_INTEGER) return false;
            const Value *y = leaf_load(L, fn, p + 1, receiver, writes, i / 5);
            if (!y || y->type != RN_INTEGER ||
                !num_small((Op)p[2].op, x->as.i, y->as.i, &result)) return false;
            if (site->plan == LEAF_BINARY) break;
            Value *slot = rn_shape_slot(L, *receiver, fn->constants[p[3].a].as.str);
            if (!slot) return false;
            writes[i / 5] = (Pending){slot, result};
        }
    }

    /* Poll at the original bytecode boundaries. A partial budget took
     * the general path above. On interruption earlier stores stay visible. */
    size_t next = site->plan == LEAF_UPDATES ? 3 : site->plan == LEAF_WRITE ? 1 : count;
    size_t stored = 0;
    for (size_t i = 0; i < count; ++i) {
        if (atomic_load_explicit(&L->interrupted, memory_order_relaxed))
            return leaf_interrupt(L, fn, i);
        if (i == next) {
            Value *slot = writes[stored].slot;
            rn_gc_preserve(L, *slot);
            *slot = writes[stored++].value;
            next += 5;
        }
    }
    L->remaining -= count;
    L->stats.instructions += count;
    ++L->stats.inlined_calls;
    *out = result;
    return true;
}
