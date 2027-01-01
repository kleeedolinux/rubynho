#include "vm.h"
#include "numeric/small.h"
#include "object/cache.h"
#include "object/shapes.h"

enum { LEAF_NONE, LEAF_READ, LEAF_WRITE, LEAF_BINARY, LEAF_UPDATES };
enum { MAX_UPDATES = 4 };
enum { FALLTHROUGH = 1, TAKEN = 2, RECURSIVE = 4 };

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

/* The other side of the comparison may contain arbitrary bytecode. */
static bool immediate_return(const Function *fn, size_t pc)
{
    if (pc >= fn->count - 1) return false;
    const Insn *ops = fn->code;
    if (ops[pc].flags || ops[pc].b || !leaf_input(fn, ops + pc)) return false;
    ++pc;
    if (ops[pc].op == OP_JUMP) {
        if (ops[pc].flags || ops[pc].b || ops[pc].a <= pc || ops[pc].a >= fn->count)
            return false;
        pc = ops[pc].a;
    }
    return ops[pc].op == OP_RETURN && !ops[pc].flags && !ops[pc].b;
}

static unsigned conditional_plan(const Function *fn)
{
    const Insn *ops = fn->code;
    size_t start = 0;
    /* Postfix "return value if condition" jumps over the return first. */
    if (ops->op == OP_JUMP) {
        if (ops->flags || ops->b || !ops->a) return LEAF_NONE;
        start = ops->a;
    }
    if (start > fn->count - 4) return LEAF_NONE;
    ops += start;
    for (unsigned i = 0; i < 4; ++i)
        if (ops[i].flags || ops[i].b) return LEAF_NONE;
    if ((ops[3].op != OP_JUMP_FALSE && ops[3].op != OP_JUMP_TRUE) ||
        ops[3].a >= fn->count || ops[2].op < OP_EQ || ops[2].op > OP_GE ||
        !leaf_input(fn, ops) || !leaf_input(fn, ops + 1)) return LEAF_NONE;
    unsigned paths = immediate_return(fn, start + 4) ? FALLTHROUGH : 0;
    if (immediate_return(fn, ops[3].a)) paths |= TAKEN;
    return paths ? RN_CONDITIONAL | paths : LEAF_NONE;
}

/* Classify a fixed, allocation-free bytecode sequence once per cold site.
 * The original function stays immutable and is still used on every miss. */
static unsigned leaf_plan(const Function *fn)
{
    const Insn *ops = fn->code;
    size_t n = fn->count;
    if (!ops || (fn->const_count && !fn->constants) || n < 2 ||
        ops[n - 1].op != OP_RETURN || fn->block || fn->captures || fn->has_rest ||
        fn->keywords || fn->reject_keywords || fn->keyword_required || fn->post_count ||
        fn->locals != fn->arity || fn->min_arity != fn->arity || fn->arity > UINT16_MAX)
        return LEAF_NONE;
    if (n >= 6) {
        unsigned plan = conditional_plan(fn);
        if (plan) return plan;
    }
    if (n > MAX_UPDATES * 5) return LEAF_NONE;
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
        if ((site.plan & RN_CONDITIONAL) && rn_vm_recursive_plan(method.as.fn, name))
            site.plan |= RECURSIVE;
        site.arity = (uint16_t)method.as.fn->arity;
        site.peak = site.plan == LEAF_READ || site.plan == LEAF_WRITE ? 1 : 2;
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

/* The call-site guard already checked the receiver and the plan has
 * validated each fixed field name. A missing layout still falls back. */
static inline Value *leaf_field(rn_State *L, const Value *receiver, String *name)
{
#if defined(__OPTIMIZE_SIZE__)
    /* Share the full probe with the runtime in size-optimized builds. */
    return rn_shape_slot(L, *receiver, name);
#else
    Instance *obj = receiver->as.instance;
    if (!obj->shape || !obj->ivars) return NULL;
    return rn_shape_cached(L, obj, name);
#endif
}

static inline const Value *latest(Value *slot, const Pending *writes, size_t n)
{
    while (n) {
        --n;
        if (slot == writes[n].slot) return &writes[n].value;
    }
    return slot;
}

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
        Value *slot = leaf_field(L, receiver, fn->constants[op->a].as.str);
        return latest(slot, writes, n);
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

static bool leaf_interrupt(rn_State *L, Function *fn, size_t pc, size_t spent)
{
    Frame interrupted = {.fn = fn, .line = fn->code[pc].line, .prev = L->frame};
    L->frame = &interrupted;
    L->remaining -= spent;
    L->stats.instructions += spent;
    rn_fail(L, RN_LIMIT, "execution interrupted");
    L->frame = interrupted.prev;
    return false;
}

static bool conditional_return(rn_State *L, const CallSite *site,
                               const Value *receiver, Value *out)
{
    Function *fn = site->entry.method.as.fn;
    const Insn *ops = fn->code;
    size_t start = ops[0].op == OP_JUMP ? ops[0].a : 0;
    const Insn *test = ops + start;
    const Value *x = leaf_load(L, fn, test, receiver, NULL, 0);
    if (!x || x->type != RN_INTEGER) return false;
    const Value *y = leaf_load(L, fn, test + 1, receiver, NULL, 0);
    Value result;
    if (!y || y->type != RN_INTEGER ||
        !num_small((Op)test[2].op, x->as.i, y->as.i, &result) ||
        result.type != RN_BOOL) return false;
    bool taken = result.as.boolean == (test[3].op == OP_JUMP_TRUE);
    size_t pc = taken ? test[3].a : start + 4;
    if (!(site->plan & (taken ? TAKEN : FALLTHROUGH)))
        return (site->plan & RECURSIVE) && L->config.jit &&
               rn_vm_recursive(L, fn, receiver, pc, 4 + (start != 0), out);
    const Value *value = leaf_load(L, fn, ops + pc, receiver, NULL, 0);
    if (!value) return false;
    bool jumps = ops[pc + 1].op == OP_JUMP;
    size_t prefix = start != 0;
    size_t count = prefix + 6 + jumps;
    if (L->remaining < count) return false;
    for (size_t i = 0; i < count; ++i) {
        if (atomic_load_explicit(&L->interrupted, memory_order_relaxed)) {
            /* Translate executed instruction count to the original line,
             * accounting for both the prefix and the skipped branch. */
            size_t at;
            if (i < prefix) at = 0;
            else if (i < prefix + 4) at = start + i - prefix;
            else if (i < prefix + 6) at = pc + (i - prefix - 4);
            else at = ops[pc + 1].a;
            return leaf_interrupt(L, fn, at, i);
        }
    }
    L->remaining -= count;
    L->stats.instructions += count;
    ++L->stats.inlined_calls;
    *out = *value;
    return true;
}

/* False with RN_OK falls back to the ordinary invocation. Check the whole
 * operation before any write, including stack space for the original frame.
 * The caller guards exact arity and an ordinary instance receiver. */
bool rn_vm_leaf(rn_State *L, const CallSite *site, const Value *receiver, Value *out)
{
    Function *fn = site->entry.method.as.fn;
    const Insn *ops = fn->code;
    size_t count = fn->count;
    if (L->depth >= L->config.call_limit ||
        L->stats.memory_used >= L->gc_threshold ||
        (size_t)site->arity + site->peak > RN_STACK_MAX - L->top) return false;
    if (site->plan & RN_CONDITIONAL) return conditional_return(L, site, receiver, out);
    if (L->remaining < count) return false;
    Pending writes[MAX_UPDATES];
    Value result = rn_nil();
    if (site->plan == LEAF_READ || site->plan == LEAF_WRITE) {
        const Value *value = leaf_load(L, fn, ops, receiver, NULL, 0);
        if (!value) return false;
        result = *value;
        if (site->plan == LEAF_WRITE) {
            Value *slot = leaf_field(L, receiver, fn->constants[ops[1].a].as.str);
            if (!slot) return false;
            writes[0] = (Pending){slot, result};
        }
    } else {
        for (size_t i = 0; i < count; i += 5) {
            const Insn *p = ops + i;
            /* For @x += step the read and write use the same symbol.
             * Keep its verified slot even if an earlier staged write is
             * the source of the current value. */
            Value *slot = NULL;
            const Value *x;
            if (site->plan == LEAF_UPDATES && p->op == OP_GET_IVAR && p->a == p[3].a) {
                slot = leaf_field(L, receiver, fn->constants[p->a].as.str);
                x = latest(slot, writes, i / 5);
            } else x = leaf_load(L, fn, p, receiver, writes, i / 5);
            if (!x || x->type != RN_INTEGER) return false;
            const Value *y = leaf_load(L, fn, p + 1, receiver, writes, i / 5);
            if (!y || y->type != RN_INTEGER ||
                !num_small((Op)p[2].op, x->as.i, y->as.i, &result)) return false;
            if (site->plan == LEAF_BINARY) break;
            if (!slot) slot = leaf_field(L, receiver, fn->constants[p[3].a].as.str);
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
            return leaf_interrupt(L, fn, i, i);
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
