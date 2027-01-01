#include "internal.h"
#include "trace.h"
#include "object/cache.h"

enum { J_HOT = 32, J_CACHE = 8, J_BATCH = 65536, J_LENGTH = 128 };

_Static_assert(J_LENGTH <= UINT8_MAX, "path cost must fit in a byte");
_Static_assert(J_LOCALS <= 8 && J_SLOTS + J_LOCALS <= UINT8_MAX,
               "object masks and symbolic references must fit in a byte");

typedef struct JLoop {
    size_t header, tail;
    unsigned hits;
    bool tried_native, try_inline;
    uint32_t access[2]; /* one-based name constant indices for [] and []= */
    JTrace trace, *other;
    JNative native;
    struct JLoop *next;
} JLoop;

static int map_local(JTrace *t, uint32_t local)
{
    for (unsigned i = 0; i < t->nlocals; ++i)
        if (t->local[i] == local) return (int)i;
    if (t->nlocals == J_LOCALS) return -1;
    t->local[t->nlocals] = local;
    return t->nlocals++;
}

static int map_constant(JTrace *t, int64_t value)
{
    for (unsigned i = 0; i < t->nconstants; ++i)
        if (t->constants[i] == value) return (int)(J_LOCALS + i);
    if (t->nconstants == J_CONST) return -1;
    t->constants[t->nconstants] = value;
    return J_LOCALS + t->nconstants++;
}

static uint8_t invert(uint8_t op)
{
    switch (op) {
    case OP_LT: return OP_GE;
    case OP_LE: return OP_GT;
    case OP_GT: return OP_LE;
    case OP_GE: return OP_LT;
    case OP_EQ: return OP_NE;
    default: return OP_EQ;
    }
}

/* Field addresses remain valid only within a single allocation-free batch.
 * Virtual locals keep each distinct field in the ordinary integer trace. */
typedef struct {
    rn_State *L;
    Value *locals;
    Value *fields[J_LOCALS];
    size_t nlocals, call_pc, extra, calls, methods;
    uint8_t args[J_LOCALS], refs[J_LOCALS], receiver;
} JInline;

/* Symbolic references begin past the last integer temporary. A local
 * assignment changes the mapping without overwriting the live object. */
static bool inline_local(JInline *ctx, JTrace *t, unsigned slot, bool load,
                         uint8_t *stack, unsigned *sp)
{
    if (!(t->objects & (1u << slot))) {
        t->objects |= (uint8_t)(1u << slot);
        ctx->refs[slot] = (uint8_t)slot;
    }
    if (load) {
        stack[(*sp)++] = (uint8_t)(J_SLOTS + ctx->refs[slot]);
    } else {
        if (!*sp || stack[*sp - 1] < J_SLOTS) return false;
        unsigned src = stack[*sp - 1] - J_SLOTS;
        if (src >= t->nlocals || !(t->objects & (1u << src))) return false;
        ctx->refs[slot] = (uint8_t)src;
    }
    return true;
}

static const CallSite *inline_target(JInline *ctx, const Function *fn, size_t pc,
                                     JTrace *t, const uint8_t *stack, unsigned sp)
{
    Insn send = fn->code[pc];
    rn_State *L = ctx->L;
    if (t->array || t->branch || send.b > J_LOCALS ||
        sp + send.b + 2 > J_SLOTS || L->keyword_slot || L->depth >= L->config.call_limit ||
        L->stats.memory_used >= L->gc_threshold || ctx->nlocals > UINT32_MAX - J_LOCALS)
        return NULL;
    unsigned base = sp - send.b - 1;
    if (stack[base] < J_SLOTS) return NULL;
    unsigned slot = stack[base] - J_SLOTS;
    if (slot >= t->nlocals || !(t->objects & (1u << slot)) ||
        t->local[slot] >= ctx->nlocals) return NULL;
    Value value = ctx->locals[t->local[slot]];
    if (value.type != RN_OBJECT || !value.as.instance || value.as.instance->singleton)
        return NULL;
    Value key = fn->constants[send.a];
    if (key.type != RN_SYMBOL || !key.as.str || !key.as.str->frozen) return NULL;
    const CallSite *site = rn_site_lookup(L, fn, pc,
                                         value.as.instance->klass, key.as.str);
    if (!site) return NULL;
    ctx->receiver = (uint8_t)slot;
    ctx->call_pc = pc;
    ++ctx->calls;
    memcpy(ctx->args, stack + base + 1, send.b);
    return site;
}

static int inline_field(JInline *ctx, JTrace *t, String *name)
{
    Value receiver = ctx->locals[t->local[ctx->receiver]];
    Value *field = rn_shape_slot(ctx->L, receiver, name);
    if (!field || field->type != RN_INTEGER) return -1;
    for (unsigned i = 0; i < t->nlocals; ++i)
        if (ctx->fields[i] == field) return (int)i;
    int slot = map_local(t, (uint32_t)ctx->nlocals + t->nlocals);
    if (slot >= 0) ctx->fields[slot] = field;
    return slot;
}

static bool assign_slot(JTrace *t, unsigned slot, uint8_t value, uint8_t *temp)
{
    if (value >= J_SLOTS) return false;
    if (value < J_TEMP) {
        if (*temp == J_SLOTS) return false;
        t->ops[t->nops++] = (JOp){OP_SET_LOCAL, *temp, value, 0};
        value = (*temp)++;
    }
    t->output[slot] = value;
    return true;
}

/* Symbolically execute one path through a lap. A stack value identifies a
 * slot whose contents survive until commit, even after a local is rebound. */
static bool lower(const Function *fn, JLoop *loop, JTrace *t, bool other, JInline *ctx)
{
    const Function *caller = fn;
    size_t end = loop->tail;
    t->cost = 1; /* The backedge itself. */
    uint8_t stack[J_SLOTS], temp = J_TEMP;
    unsigned sp = 0;
    for (size_t cursor = loop->header; cursor < end;) {
        size_t pc = cursor++;
        Insn ins = fn->code[pc];
        ++t->cost;
        if (ins.flags && !(ins.op == OP_SEND && ins.flags == 1)) return false;
        if (t->nops == J_MAX_OPS || sp >= J_SLOTS) return false;
        switch (ins.op) {
        case OP_JUMP:
            if (ins.b || ins.a <= pc || ins.a > loop->tail) return false;
            cursor = ins.a;
            break;
        case OP_NIL:
            /* An omitted else produces nil when the if result is discarded. */
            if (++pc >= end || fn->code[pc].op != OP_POP ||
                fn->code[pc].flags) return false;
            ++cursor;
            ++t->cost;
            break;
        case OP_CONST: {
            if (ins.a >= fn->const_count || fn->constants[ins.a].type != RN_INTEGER)
                return false;
            int slot = map_constant(t, fn->constants[ins.a].as.i);
            if (slot < 0) return false;
            stack[sp++] = (uint8_t)slot;
            break;
        }
        case OP_GET_IVAR: case OP_SET_IVAR:
        case OP_GET_LOCAL: case OP_SET_LOCAL: {
            int slot;
            bool load = ins.op == OP_GET_LOCAL || ins.op == OP_GET_IVAR;
            if (ins.op == OP_GET_IVAR || ins.op == OP_SET_IVAR) {
                if (!ctx || fn == caller || ins.a >= fn->const_count ||
                    fn->constants[ins.a].type != RN_SYMBOL) return false;
                slot = inline_field(ctx, t, fn->constants[ins.a].as.str);
            } else {
                if (ins.b || ins.a >= fn->locals) return false;
                if (fn != caller) {
                    if (!load || ins.a >= J_LOCALS) return false;
                    stack[sp++] = ctx->args[ins.a];
                    break;
                }
                slot = map_local(t, ins.a);
                if (ctx && slot >= 0 && ins.a < ctx->nlocals &&
                    ctx->locals[ins.a].type == RN_OBJECT) {
                    if (!inline_local(ctx, t, (unsigned)slot, load, stack, &sp))
                        return false;
                    break;
                }
            }
            if (slot < 0) return false;
            if (load) {
                stack[sp++] = t->output[slot] ? t->output[slot] : (uint8_t)slot;
            } else if (!sp || !assign_slot(t, (unsigned)slot, stack[sp-1], &temp))
                return false;
            break;
        }
        case OP_RETURN:
            if (!ctx || fn == caller || pc + 1 != end) return false;
            fn = caller;
            cursor = ctx->call_pc + 1;
            end = loop->tail;
            break;
        case OP_ARRAY: {
            /* A fresh local receives the whole literal. Earlier assignments,
             * aliases and skipped instructions complicate recovery on OOM.
             * A straight prefix makes the source offset its exact charge. */
            if (ctx || t->branch || t->array || ins.b || !ins.a || ins.a != sp ||
                sp > J_ITEMS || sp + t->nops > J_MAX_OPS || end - cursor < 2 ||
                t->cost != pc - loop->header + 2) return false;
            Insn set = fn->code[cursor], pop = fn->code[cursor + 1];
            if (set.op != OP_SET_LOCAL || set.flags || set.b || set.a >= fn->locals ||
                pop.op != OP_POP || pop.flags || pop.b) return false;
            for (unsigned i = 0; i < t->nlocals; ++i)
                if (t->output[i] || t->local[i] == set.a) return false;
            int slot = map_local(t, set.a);
            if (slot < 0) return false;
            t->array = (uint8_t)(slot + 1);
            t->literal = (uint8_t)(t->cost - 1);
            for (unsigned i = 0; i < sp; ++i)
                t->ops[t->nops++] = (JOp){J_ITEM, 0, stack[i], stack[i]};
            sp = 0;
            cursor += 2;
            t->cost += 2;
            break;
        }
        case OP_SEND: {
            if (fn != caller || sp <= ins.b || ins.a >= fn->const_count) return false;
            if (ctx) {
                const CallSite *site = inline_target(ctx, fn, pc, t, stack, sp);
                if (!site) return false;
                Value method = site->entry.method;
                sp -= ins.b + 1;
                if (method.type == RN_SYMBOL || method.type == RN_STRING) {
                    bool writer = method.type == RN_STRING;
                    if (ins.b != (unsigned)writer || (!writer && ins.flags)) return false;
                    int field = inline_field(ctx, t, method.as.str);
                    if (field < 0) return false;
                    if (writer) {
                        if (!assign_slot(t, (unsigned)field, ctx->args[0], &temp))
                            return false;
                        stack[sp++] = ctx->args[0];
                    } else {
                        stack[sp++] = t->output[field] ? t->output[field] : (uint8_t)field;
                    }
                    break;
                }
                if (ins.flags || method.type != RN_FUNCTION || !site->plan ||
                    (site->plan & RN_CONDITIONAL) ||
                    site->arity != ins.b) return false;
                fn = method.as.fn;
                ++ctx->methods;
                ctx->extra += fn->count;
                if (loop->tail - loop->header + ctx->extra >= J_LENGTH) return false;
                end = fn->count;
                cursor = 0;
                break;
            }
            bool store = ins.b == 2;
            Value key = fn->constants[ins.a];
            if ((!store && (ins.b != 1 || ins.flags)) || ins.a == UINT32_MAX ||
                key.type != RN_SYMBOL || !key.as.str || !key.as.str->frozen ||
                !rn_name_is(key.as.str, store ? "[]=" : "[]")) {
                if (!t->branch && !t->array) loop->try_inline = true;
                return false;
            }
            unsigned base = sp - ins.b - 1;
            uint8_t recv = stack[base], index = stack[base + 1];
            if (recv >= t->nlocals || (t->array && t->array != recv + 1))
                return false;
            t->array = (uint8_t)(recv + 1);
            loop->access[store] = ins.a + 1;
            if (store) {
                uint8_t value = stack[base + 2];
                t->ops[t->nops++] = (JOp){J_STORE, 0, index, value};
                stack[base] = value;
            } else {
                if (temp == J_SLOTS) return false;
                t->ops[t->nops++] = (JOp){J_LOAD, temp, index, index};
                stack[base] = temp++;
            }
            sp = base + 1;
            break;
        }
        case OP_DUP_N:
            if (!ins.a || ins.a > sp || ins.a > J_SLOTS - sp) return false;
            memcpy(stack + sp, stack + sp - ins.a, ins.a);
            sp += ins.a;
            break;
        case OP_DUP:
            if (!sp) return false;
            stack[sp] = stack[sp-1];
            ++sp;
            break;
        case OP_POP:
            if (!sp) return false;
            --sp;
            break;
        case OP_NEG: case OP_BNOT: {
            if (!sp || temp == J_SLOTS) return false;
            bool neg = ins.op == OP_NEG;
            /* Keep a negative literal divisor invariant in the trace. */
            unsigned input = stack[sp-1];
            if (neg && input >= J_LOCALS && input < J_TEMP &&
                t->constants[input - J_LOCALS] != INT64_MIN) {
                int fixed = map_constant(t, -t->constants[input - J_LOCALS]);
                if (fixed < 0) return false;
                stack[sp-1] = (uint8_t)fixed;
                break;
            }
            int slot = map_constant(t, neg ? 0 : -1);
            if (slot < 0) return false;
            uint8_t op = neg ? OP_SUB : OP_XOR;
            t->ops[t->nops++] = (JOp){op, temp, (uint8_t)slot, stack[sp-1]};
            stack[sp-1] = temp++;
            break;
        }
        case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD:
        case OP_AND: case OP_OR: case OP_XOR:
            if (sp < 2 || temp == J_SLOTS) return false;
            if (ins.op == OP_MOD && stack[sp-1] >= J_LOCALS && stack[sp-1] < J_TEMP) {
                /* Ruby floor remainder for a positive power of two. */
                unsigned rhs = stack[sp-1];
                int64_t d = t->constants[rhs - J_LOCALS];
                if (!d) return false;
                if (d > 0 && !(d & (d - 1))) {
                    int slot = map_constant(t, d - 1);
                    if (slot < 0) return false;
                    ins.op = OP_AND;
                    stack[sp-1] = (uint8_t)slot;
                }
            }
            t->ops[t->nops++] = (JOp){ins.op, temp, stack[sp-2], stack[sp-1]};
            stack[sp-2] = temp++;
            --sp;
            break;
        case OP_LT: case OP_LE: case OP_GT: case OP_GE: case OP_EQ: case OP_NE: {
            if (sp != 2 || ++pc >= end) return false;
            ++cursor;
            Insn jump = fn->code[pc];
            ++t->cost;
            if (jump.flags || jump.b || jump.a <= pc || jump.a >= fn->count)
                return false;
            if (jump.a <= loop->tail) {
                if (t->branch) return false;
                t->branch = (uint8_t)(t->nops + 1);
                if (other) cursor = jump.a;
            }
            if (jump.op == OP_JUMP_TRUE) ins.op = invert(ins.op);
            else if (jump.op != OP_JUMP_FALSE) return false;
            t->ops[t->nops++] = (JOp){ins.op, 0, stack[0], stack[1]};
            sp = 0;
            break;
        }
        default: return false;
        }
    }
    return fn == caller && !sp && j_valid(t);
}

static bool fits(const rn_State *L, size_t bytes)
{
    return L->stats.memory_used <= L->config.memory_limit &&
           bytes <= L->config.memory_limit - L->stats.memory_used;
}

static void j_copy_inputs(JTrace *dst, const JTrace *src)
{
    dst->nlocals = src->nlocals;
    dst->nconstants = src->nconstants;
    memcpy(dst->local, src->local, sizeof dst->local);
    memcpy(dst->constants, src->constants, sizeof dst->constants);
}

static bool loop_compile(rn_State *L, const Function *fn, JLoop *loop)
{
    JTrace *t = &loop->trace;
    if (!lower(fn, loop, t, false, NULL)) return false;
    if (!t->branch) return true;

    /* Preserve slot numbering in the shared prefix. Each path has its own
     * output map and cost, so unselected operations cannot overflow. */
    JTrace other = {0};
    j_copy_inputs(&other, t);
    if (!lower(fn, loop, &other, true, NULL) || t->branch != other.branch ||
        memcmp(t->ops, other.ops, t->branch * sizeof(JOp))) return false;
    j_copy_inputs(t, &other);
    if (!fits(L, sizeof other)) return false;
    loop->other = rn_resize(L, NULL, 0, sizeof other);
    if (!loop->other) return false;
    *loop->other = other;
    return true;
}

static JLoop *loop_lookup(rn_State *L, Function *fn, size_t header, size_t tail)
{
    JLoop *p = fn->jit;
    unsigned count = 0;
    for (; p; p = p->next) {
        if (p->tail == tail && p->header == header) return p;
        ++count;
    }
    if (count == J_CACHE || !fits(L, sizeof *p)) return NULL;
    p = rn_resize(L, NULL, 0, sizeof *p);
    if (p) {
        *p = (JLoop){.header = header, .tail = tail, .next = fn->jit};
        fn->jit = p;
    }
    return p;
}

void rn_jit_free(rn_State *L, Function *fn)
{
    while (fn->jit) {
        JLoop *p = fn->jit;
        fn->jit = p->next;
        if (p->native.mem) {
            size_t bytes = p->native.size;
            j_release(&p->native);
            rn_release(L, bytes);
        }
        if (p->other) rn_resize(L, p->other, sizeof *p->other, 0);
        rn_resize(L, p, sizeof *p, 0);
    }
}

/* The dispatch cache records only unmetered lookups and is cleared on
 * method/ancestor edits and collection. Require a fresh miss on the actual
 * receiver class, then rule out a host callback. Recheck at every entry. */
static bool j_builtin_access(rn_State *L, const Function *fn, const JLoop *p, Value recv)
{
    if (recv.type != RN_ARRAY || !recv.as.array || L->keyword_slot) return false;
    for (unsigned i = 0; i < 2; ++i) {
        if (!p->access[i]) continue;
        if (p->access[i] > fn->const_count) return false;
        Value key = fn->constants[p->access[i] - 1];
        if (!rn_builtin_index(L, key, i != 0)) return false;
    }
    return true;
}

/* Compare object identity, including scratch locals that alias a receiver.
 * After one or two iterations, all bindings must repeat exactly. */
static bool same_bindings(const JInline *ctx, const JTrace *t)
{
    for (unsigned i = 0; i < t->nlocals; ++i) {
        if (!(t->objects & (1u << i))) continue;
        if (ctx->locals[t->local[i]].as.instance !=
            ctx->locals[t->local[ctx->refs[i]]].as.instance) return false;
    }
    return true;
}

/* Rebind on entry to each batch. The two passes share integer slots for
 * identical fields even when two different locals name the same object.
 * No object or field address is retained by the loop cache. */
static bool inline_batch(rn_State *L, const Function *fn, JLoop *loop,
                         Value *locals, size_t nlocals, size_t *next_pc)
{
    JInline ctx = {.L = L, .locals = locals, .nlocals = nlocals};
    JTrace trace = {0}, second = {0};
    if (!lower(fn, loop, &trace, false, &ctx) || !ctx.calls) goto miss;
    const size_t calls = ctx.calls, methods = ctx.methods;
    const bool alternate = !same_bindings(&ctx, &trace);
    Value odd[J_LOCALS];
    if (alternate) {
        for (unsigned i = 0; i < trace.nlocals; ++i)
            if (trace.objects & (1u << i))
                odd[i] = locals[trace.local[ctx.refs[i]]];
        j_copy_inputs(&second, &trace);
        second.objects = trace.objects;
        ctx.extra = ctx.calls = ctx.methods = 0;
        if (!lower(fn, loop, &second, false, &ctx) ||
            trace.objects != second.objects || calls != ctx.calls ||
            !same_bindings(&ctx, &second)) goto miss;
        j_copy_inputs(&trace, &second);
    }
    int64_t slots[J_SLOTS] = {0};
    for (size_t i = 0; i < trace.nlocals; ++i) {
        if (trace.objects & (1u << i)) continue;
        if (!ctx.fields[i]) {
            if (trace.local[i] >= nlocals) goto miss;
            ctx.fields[i] = &locals[trace.local[i]];
        }
        if (ctx.fields[i]->type != RN_INTEGER) goto miss;
        slots[i] = ctx.fields[i]->as.i;
    }
    for (size_t i = 0; i < trace.nconstants; ++i)
        slots[J_LOCALS + i] = trace.constants[i];

    size_t cost = trace.cost > second.cost ? trace.cost : second.cost;
    uint64_t allowed = L->remaining / cost;
    if (!allowed) return false;
    size_t limit = allowed < J_BATCH ? (size_t)allowed : J_BATCH;
    L->stats.jit_compiles += alternate ? 2 : 1;
    ++L->stats.jit_entries;
    size_t done = alternate ? j_alternate(&trace, &second, slots, limit)
                            : j_portable(&trace, slots, limit);
    if (done < limit) ++L->stats.jit_exits;
    if (!done || done > limit) return false;
    size_t pairs = alternate ? done / 2 : 0;
    if (!rn_charge(L, (done - pairs) * trace.cost + pairs * second.cost))
        return false;
    for (size_t i = 0; i < trace.nlocals; ++i) {
        if (trace.objects & (1u << i)) {
            if (alternate && (done & 1)) {
                Value *target = &locals[trace.local[i]];
                rn_gc_preserve(L, *target);
                *target = odd[i];
            }
        } else if (trace.output[i] || second.output[i]) {
            *ctx.fields[i] = rn_int(slots[i]);
        }
    }
    L->stats.inlined_calls += (done - pairs) * methods + pairs * ctx.methods;
    L->stats.cache_hits += done * calls;
    *next_pc = loop->header;
    return true;
miss:
    loop->try_inline = false;
    return false;
}

bool rn_jit_loop(rn_State *L, Function *fn, size_t header, size_t tail,
                 Value *locals, size_t nlocals, size_t *next_pc)
{
    if (!L->config.jit || L->status != RN_OK || !locals || header >= tail ||
        tail - header >= J_LENGTH || tail >= fn->count ||
        fn->code[tail].op != OP_JUMP || fn->code[tail].a != header ||
        fn->code[tail].flags || fn->code[tail].b ||
        L->top > RN_STACK_MAX - J_SLOTS) return false;
    JLoop *p = loop_lookup(L, fn, header, tail);
    if (!p) return false;
    if (p->hits < J_HOT) {
        if (++p->hits < J_HOT) return false;
        if (!loop_compile(L, fn, p)) {
            p->trace.nops = 0;
        } else ++L->stats.jit_compiles;
    }
    if (p->try_inline) return inline_batch(L, fn, p, locals, nlocals, next_pc);

    const JTrace *t = &p->trace;
    if (!t->nops) return false;
    if (t->literal && L->stats.memory_used >= L->gc_threshold) return false;
    int64_t slots[J_SLOTS];
    Array *array = NULL;
    for (size_t i = 0; i < t->nlocals; ++i) {
        size_t local = t->local[i];
        if (local >= nlocals) return false;
        if (t->array == i + 1) {
            if (!j_builtin_access(L, fn, p, locals[local])) return false;
            array = locals[local].as.array;
        } else {
            if (locals[local].type != RN_INTEGER) return false;
            slots[i] = locals[local].as.i;
        }
    }
    for (size_t i = 0; i < t->nconstants; ++i)
        slots[J_LOCALS + i] = t->constants[i];

    /* Reserve capacity for the longer path. Charge only executed bytecodes. */
    size_t cost = t->cost;
    if (p->other && p->other->cost > cost) cost = p->other->cost;
    uint64_t allowed = L->remaining / cost;
    if (!allowed) return false;
    size_t limit = allowed < J_BATCH ? (size_t)allowed : J_BATCH;
    if (L->config.native_jit && !array && !p->other && !p->tried_native) {
        p->tried_native = true;
        size_t bytes = j_page_size();
        if (bytes && fits(L, bytes) && rn_reserve(L, bytes) &&
            !j_native(&p->native, t))
            rn_release(L, bytes);
    }
    ++L->stats.jit_entries;
    if (p->native.entry) ++L->stats.jit_native_entries;
    size_t done, spent = 0;
    if (t->literal) {
        /* An allocation failure reports the literal's line and preserves
         * the previous iteration, even in a captured frame. */
        if (L->frame) L->frame->line = fn->code[header + t->literal - 1].line;
        Array *last = NULL;
        done = j_literals(t, slots, limit, L, &last);
        if (done) {
            Value *target = &locals[t->local[t->array - 1]];
            rn_gc_preserve(L, *target);
            *target = rn_obj(RN_ARRAY, last);
        }
    } else if (array) {
        done = j_array(t, slots, limit, L, array);
    } else if (p->other) {
        done = j_paths(t, p->other, slots, limit, &spent);
    } else {
        done = p->native.entry ? p->native.entry(slots, limit)
                               : j_portable(t, slots, limit);
        spent = done * cost;
    }
    if (done < limit) ++L->stats.jit_exits;
    if (!done) return false;
    if (done > limit || (!array && !rn_charge(L, spent))) return false;
    for (size_t i = 0; i < t->nlocals; ++i)
        if (t->output[i] || (p->other && p->other->output[i]))
            locals[t->local[i]] = rn_int(slots[i]);
    /* Reexecute the guard or any incomplete iteration in the interpreter. */
    *next_pc = header;
    return true;
}
