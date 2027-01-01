#include "vm.h"
#include "../numeric/small.h"
#include "object/cache.h"
#include "object/shapes.h"

static inline bool rn_vm_binary(rn_State *L, Op op, Value a, Value b, Value *out)
{
    if (a.type == RN_INTEGER && b.type == RN_INTEGER &&
        num_small(op, a.as.i, b.as.i, out))
        return true;
    return rn_binary(L, op, a, b, out);
}

#include "specialize.h"
#include "builtins.h"

/* Locals live at stable addresses. Only a lexical reference crosses an
 * environment boundary. The compiler places every captured scope on heap. */
static Value *local_slot(Frame *f, Value *locals, Insn ins)
{
    if (!ins.b) return ins.a < f->fn->locals ? &locals[ins.a] : NULL;
    Env *env = rn_vm_parent(f);
    for (unsigned depth = 1; depth < ins.b && env; ++depth)
        env = env->parent;
    return env && ins.a < env->count ? &env->values[ins.a] : NULL;
}

/* Calls with only required parameters and no escaped locals have the
 * same stack layout on every invocation. Copy arguments into the same
 * slots used by the general binder, preserving the caller and GC roots. */
static bool invoke_cached(rn_State *L, Frame *caller, const DispatchEntry *entry,
                          size_t pos, uint16_t argc, Value *out)
{
    Function *method = entry->method.as.fn;
    Value *receiver = &L->stack[pos];
    size_t top = L->top;
    if (!method || method->captures || method->block || method->keywords ||
        method->reject_keywords || method->keyword_required ||
        method->has_rest || method->post_count || method->min_arity != argc ||
        method->arity != argc || method->locals != argc || argc > RN_STACK_MAX - top)
        return rn_execute(L, method, *receiver, entry->owner, NULL, argc, receiver + 1,
                          rn_nil(), out);

    if (!rn_enter(L)) return false;
    Value *locals = L->stack + top;
    if (argc == 1) *locals = receiver[1];
    else if (argc) memcpy(locals, receiver + 1, argc * sizeof(Value));
    Frame frame = {
        .fn = method, .owner = entry->owner, .self = *receiver,
        .base = top + argc, .prev = caller
    };
    L->frame = &frame;
    L->base = L->top = frame.base;
    bool ok = rn_vm_run(L, &frame, locals, argc, out);
    L->frame = caller;
    L->top = top;
    L->base = caller->base;
    rn_leave(L);
    return ok;
}

/* A warmed key predicts a dense slot. Verify its actual name on every
 * receiver. Small untracked instances can still use a bounded scan. */
#if !defined(__OPTIMIZE_SIZE__) && (defined(__GNUC__) || defined(__clang__))
__attribute__((always_inline))
#endif
static inline Value *instance_slot(rn_State *L, Value self, Value key)
{
    if (self.type != RN_OBJECT || !self.as.instance ||
        key.type != RN_SYMBOL || !key.as.str || key.as.str->len >= 64)
        return NULL;
    const Instance *instance = self.as.instance;
    Fields *fields = instance->ivars;
    if (!fields) return NULL;
    if (!instance->shape) return rn_untracked_slot(fields, key.as.str);
    return rn_shape_cached(L, instance, key.as.str);
}

/* Every operand is visible to GC while executing a slow path. Stack storage
 * is fixed for the lifetime of a state, including calls back into the VM. */
bool rn_vm_run(rn_State *L, Frame *f, Value *locals, size_t given, Value *out)
{
    Function *fn = f->fn;
    Value *stack = L->stack;
    VMHandlers handlers;
    handlers.count = 0;
    size_t pc = 0;
    if (!fn->code || (fn->const_count && !fn->constants)) return rn_vm_bad(L);

    for (;;) {
        if (pc >= fn->count || L->top < f->base || L->top > RN_STACK_MAX)
            return rn_vm_bad(L);
        const Insn ins = fn->code[pc++];
        f->line = ins.line;
        if (!rn_tick(L)) return false;
        if (L->stats.memory_used >= L->gc_threshold) rn_safepoint(L);

        const size_t top = L->top;
        const size_t available = top - f->base;
        Value result;
        switch (ins.op) {
        case OP_NIL: result = rn_nil(); goto push;
        case OP_FALSE: result = rn_bool(false); goto push;
        case OP_TRUE: result = rn_bool(true); goto push;
        case OP_SELF: {
            /* A call such as step(n - 1) first pushes self and then an
             * integer argument. Reserve space for both original operands. */
            const Insn *arg = fn->code + pc;
            if (fn->count - pc >= 3 && arg->op == OP_GET_LOCAL &&
                !arg->b && !arg->flags && arg->a < fn->locals &&
                top <= RN_STACK_MAX - 3 && L->remaining >= 3 &&
                L->stats.memory_used < L->gc_threshold) {
                result = locals[arg->a];
                if (result.type == RN_INTEGER && integer_pair(fn, locals, pc + 1, &result)) {
                    if (!special_group(L, f, arg, 3, NULL, result)) return false;
                    stack[top] = f->self;
                    stack[top + 1] = result;
                    L->top = top + 2;
                    pc += 3;
                    continue;
                }
            }
            result = f->self;
            goto push;
        }
        case OP_GET_BLOCK: result = f->block; goto push;
        case OP_CONST:
            if (ins.a >= fn->const_count) return rn_vm_bad(L);
            result = fn->constants[ins.a];
            if (result.type == RN_STRING) {
                String *s = result.as.str;
                if (!s) return rn_vm_bad(L);
                if (s->len >= 64 && !rn_charge(L, s->len / 64)) return false;
                String *copy = rn_string_new(L, s->len);
                if (!copy) return false;
                memcpy(copy->data, s->data, s->len);
                copy->hash = s->hash;
                result = rn_obj(RN_STRING, copy);
            }
            goto push;
        case OP_POP:
            if (!available) return rn_vm_bad(L);
            --L->top;
            continue;
        case OP_DUP:
            if (!available) return rn_vm_bad(L);
            result = stack[top - 1];
            goto push;
        case OP_DUP_N:
            if (!ins.a || ins.a > available) return rn_vm_bad(L);
            if (ins.a > RN_STACK_MAX - top)
                return rn_fail(L, RN_LIMIT, "VM stack overflow");
            memcpy(&stack[top], &stack[top - ins.a], ins.a * sizeof(Value));
            L->top += ins.a;
            continue;
        case OP_SWAP:
            if (available < 2) return rn_vm_bad(L);
            result = stack[top - 1];
            stack[top - 1] = stack[top - 2];
            stack[top - 2] = result;
            continue;
        case OP_GET_LOCAL: case OP_SET_LOCAL: {
            Value *slot = local_slot(f, locals, ins);
            if (!slot) return rn_vm_bad(L);
            if (ins.op == OP_GET_LOCAL) {
                result = *slot;
                const Insn *pair = fn->code + pc;
                size_t left = fn->count - pc;
                if (ins.b || ins.flags || left < 2 || L->remaining < 2) goto push;
                /* Transfer a local directly while preserving the temporary
                 * stack slot check and polling before both store and discard. */
                if (pair[0].op == OP_SET_LOCAL && pair[1].op == OP_POP &&
                    !pair[0].flags && !pair[0].b && !pair[1].flags && !pair[1].b &&
                    pair[0].a < fn->locals && top < RN_STACK_MAX &&
                    L->stats.memory_used < L->gc_threshold) {
                    if (!special_group(L, f, pair, 2, locals + pair[0].a, result))
                        return false;
                    pc += 2;
                    continue;
                }
                /* Load both operands of expressions like a + b.to_s in
                 * one dispatch. Root both before calling a fallback. */
                if (pair[0].op == OP_GET_LOCAL && pair[1].op == OP_SEND &&
                    !pair[0].flags && !pair[0].b && !pair[1].flags && !pair[1].b &&
                    pair[0].a < fn->locals && pair[1].a < fn->const_count &&
                    top <= RN_STACK_MAX - 2 && !L->keyword_slot && L->status == RN_OK &&
                    L->stats.memory_used < L->gc_threshold &&
                    vm_leaf_candidate(locals[pair[0].a], fn->constants[pair[1].a])) {
                    if (!special_group(L, f, pair, 2, NULL, result)) return false;
                    stack[top] = result;
                    stack[top + 1] = locals[pair[0].a];
                    L->top = top + 2;
                    pc += 2;
                    if (!vm_call_leaf(L, f, &pc, locals, fn->constants[pair[1].a].as.str))
                        goto failed;
                    continue;
                }
                if (result.type != RN_INTEGER || top > RN_STACK_MAX - 2 ||
                    !integer_pair(fn, locals, pc, &result)) goto push;
                if (left >= 3 && !pair[2].flags && !pair[2].b) {
                    const Insn next = pair[2];
                    if (next.op == OP_SET_LOCAL && next.a < fn->locals &&
                        left >= 4 && pair[3].op == OP_POP && !pair[3].flags &&
                        !pair[3].b && L->remaining >= 4) {
                        if (!special_group(L, f, pair, 4, locals + next.a, result))
                            return false;
                        pc += 4;
                        continue;
                    }
                    if (result.type == RN_BOOL && next.a < fn->count &&
                        (next.op == OP_JUMP_TRUE || next.op == OP_JUMP_FALSE) &&
                        L->remaining >= 3) {
                        if (!special_group(L, f, pair, 3, NULL, result)) return false;
                        if (result.as.boolean == (next.op == OP_JUMP_TRUE)) {
                            pc = next.a;
                            if (handlers.count) rn_vm_unwind_jump(&handlers, pc);
                        } else pc += 3;
                        continue;
                    }
                }
                if (!special_group(L, f, pair, 2, NULL, result)) return false;
                pc += 2;
                goto push;
            }
            if (!available) return rn_vm_bad(L);
            rn_gc_preserve(L, *slot);
            *slot = stack[top - 1];
            if (pc < fn->count && fn->code[pc].op == OP_POP &&
                !fn->code[pc].flags && !fn->code[pc].b && L->remaining) {
                f->line = fn->code[pc].line;
                if (!rn_tick(L)) return false;
                --L->top;
                ++pc;
            }
            continue;
        }
        case OP_GET_IVAR: case OP_SET_IVAR:
            if (!ins.flags && ins.a < fn->const_count) {
                Value *slot = instance_slot(L, f->self, fn->constants[ins.a]);
                if (slot) {
                    if (ins.op == OP_GET_IVAR) {
                        result = *slot;
                        goto push;
                    }
                    if (!available) return rn_vm_bad(L);
                    rn_gc_preserve(L, *slot);
                    *slot = stack[top - 1];
                    continue;
                }
            }
            /* fall through */
        case OP_GET_GLOBAL: case OP_SET_GLOBAL:
        case OP_GET_CONST: case OP_SET_CONST: case OP_GET_SCOPED_CONST:
        case OP_DEF: case OP_CLASS:
            if (!rn_vm_variable(L, f, ins)) goto failed;
            continue;
        case OP_NEG: case OP_NOT: case OP_BNOT:
            if (!available) return rn_vm_bad(L);
            if (!rn_unary(L, (Op)ins.op, stack[top - 1], &result)) goto failed;
            stack[top - 1] = result;
            continue;
        case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD: case OP_POW:
        case OP_EQ: case OP_NE: case OP_LT: case OP_LE: case OP_GT: case OP_GE:
        case OP_CMP: case OP_CASE_EQ: case OP_AND: case OP_OR: case OP_XOR:
        case OP_SHL: case OP_SHR:
            if (available < 2) return rn_vm_bad(L);
            if (ins.op == OP_CASE_EQ && (ins.flags & 1) && stack[top - 2].type != RN_CLASS) {
                rn_fail(L, RN_TYPE, "class or module required for rescue clause");
                goto failed;
            }
            if (!rn_vm_binary(L, (Op)ins.op, stack[top - 2], stack[top - 1], &result))
                goto failed;
            stack[top - 2] = result;
            L->top = top - 1;
            continue;
        case OP_MARK_STACK:
            if (ins.a >= fn->locals) return rn_vm_bad(L);
            locals[ins.a] = rn_int((int64_t)available);
            continue;
        case OP_JUMP: case OP_JUMP_FALSE: case OP_JUMP_TRUE: case OP_JUMP_ARG_GIVEN: {
            if (ins.a >= fn->count) return rn_vm_bad(L);
            if (ins.op == OP_JUMP_ARG_GIVEN) {
                if (given <= ins.b) continue;
            } else if (ins.op != OP_JUMP) {
                if (!available) return rn_vm_bad(L);
                if (rn_truthy(stack[--L->top]) != (ins.op == OP_JUMP_TRUE)) continue;
            }
            if (ins.op == OP_JUMP && ins.b) {
                /* A loop exit discards unfinished expressions, preserving
                 * the break value above the loop's original operands. */
                if (ins.b > fn->locals) return rn_vm_bad(L);
                Value mark = locals[ins.b - 1];
                bool keep = (ins.flags & 2) != 0;
                if (mark.type != RN_INTEGER || mark.as.i < 0 ||
                    (uint64_t)mark.as.i + keep > available) return rn_vm_bad(L);
                L->top = f->base + (size_t)mark.as.i;
                if (keep) stack[L->top++] = stack[top - 1];
            }
            const size_t tail = pc - 1;
            pc = ins.a;
            if (ins.op == OP_JUMP && !ins.b && pc < tail && L->config.jit) {
                /* On guard failure resume at the loop header, including
                 * any iterations already committed by the compiled loop. */
                size_t next = pc;
                if (rn_jit_loop(L, fn, pc, tail, locals, fn->locals, &next))
                    pc = next;
                if (L->status != RN_OK) goto failed;
            }
            if (handlers.count) rn_vm_unwind_jump(&handlers, pc);
            continue;
        }
        case OP_PATTERN_KEY:
            if (ins.flags || ins.b < 2 || (ins.b & 1) || ins.b >= available ||
                ins.a >= fn->const_count || fn->constants[ins.a].type != RN_SYMBOL ||
                !fn->constants[ins.a].as.str || stack[top - 2].type != RN_HASH)
                return rn_vm_bad(L);
            if (!rn_truthy(stack[top - 1])) {
                rn_vm_key_error(L, stack[top - 1 - ins.b], stack[top - 2], fn->constants[ins.a]);
                goto failed;
            }
            --L->top;
            continue;
        case OP_DECONSTRUCT:
            if (!rn_vm_deconstruct(L, f, ins)) goto failed;
            continue;
        case OP_ARRAY: case OP_HASH: case OP_RANGE:
            if (!rn_vm_literal(L, f, ins)) goto failed;
            continue;
        case OP_CLOSURE:
            if (ins.a >= fn->const_count || fn->constants[ins.a].type != RN_FUNCTION)
                return rn_vm_bad(L);
            if (!rn_vm_closure(L, f, fn->constants[ins.a].as.fn, &result)) goto failed;
            goto push;
        case OP_SEND:
            if (ins.flags <= 1 && !L->keyword_slot && L->status == RN_OK &&
                ins.b < available && ins.a < fn->const_count) {
                size_t pos = top - ins.b - 1;
                Value key = fn->constants[ins.a];
                bool store = ins.b == 2;
                if (stack[pos].type == RN_ARRAY && (store || (ins.b == 1 && !ins.flags)) &&
                    stack[pos + 1].type == RN_INTEGER && rn_builtin_index(L, key, store)) {
                    Array *a = stack[pos].as.array;
                    int64_t index = stack[pos + 1].as.i;
                    if (store) {
                        result = stack[pos + 2];
                        if (!rn_array_set(L, a, index, result)) goto failed;
                    } else result = rn_array_get(a, index);
                    stack[pos] = result;
                    L->top = pos + 1;
                    continue;
                }
                Value recv = stack[pos];
                if (!ins.flags && !ins.b && vm_leaf_candidate(recv, key)) {
                    if (!vm_call_leaf(L, f, &pc, locals, key.as.str)) goto failed;
                    continue;
                }
                if ((!ins.flags || ins.b) && recv.type == RN_OBJECT && recv.as.instance &&
                    !recv.as.instance->singleton && key.type == RN_SYMBOL &&
                    key.as.str && key.as.str->frozen) {
                    const Class *klass = recv.as.instance->klass;
                    size_t at = pc - 1;
                    const CallSite *site = rn_site_lookup(L, fn, at, klass, key.as.str);
                    if (site) {
                        ++L->stats.cache_hits;
                        Value method = site->entry.method;
                        if (method.type == RN_FUNCTION) {
                            if (!site->plan || site->arity != ins.b ||
                                !rn_vm_leaf(L, site, stack + pos, &result)) {
                                if (L->status != RN_OK ||
                                    !invoke_cached(L, f, &site->entry, pos, ins.b, &result))
                                    goto failed;
                            }
                        } else if ((method.type == RN_SYMBOL && !ins.b) ||
                                   (method.type == RN_STRING && ins.b == 1)) {
                            /* A generated reader or writer carries a field
                             * name, never a pointer into an old receiver. */
                            String *field = method.as.str;
                            Value *slot = instance_slot(L, recv, rn_obj(RN_SYMBOL, field));
                            if (ins.b) {
                                result = stack[pos + 1];
                                if (slot) {
                                    rn_gc_preserve(L, *slot);
                                    *slot = result;
                                } else if (!rn_set_ivar(L, recv, field, result)) goto failed;
                            } else if (slot) result = *slot;
                            else if (!rn_get_ivar(L, recv, field, &result)) goto failed;
                        } else if (!rn_send(L, recv, key.as.str, ins.b, stack + pos + 1,
                                            rn_nil(), &result)) goto failed;
                    } else {
                        ++L->stats.cache_misses;
                        result = rn_nil();
                        if (!rn_send(L, recv, key.as.str, ins.b, stack + pos + 1,
                                     rn_nil(), &result)) goto failed;
                        rn_site_fill(L, fn, at, klass, key.as.str);
                    }
                    stack[pos] = ins.flags ? stack[top - 1] : result;
                    L->top = pos + 1;
                    continue;
                }
            }
            /* fall through */
        case OP_SEND_BLOCK: case OP_YIELD: case OP_SUPER:
            if (!rn_vm_call(L, f, ins, (int)fn->arity, locals)) goto failed;
            continue;
        case OP_TRY:
            if (!rn_vm_try(L, &handlers, pc, ins.a)) return false;
            continue;
        case OP_END_TRY:
            if (ins.flags & 1) {
                if (!rn_vm_resume_unwind(L)) goto failed;
            } else if (!rn_vm_end_try(L, &handlers)) return false;
            continue;
        case OP_RETURN: case OP_NEXT: case OP_BREAK:
            if (!available) return rn_vm_bad(L);
            if ((ins.op == OP_RETURN && (ins.flags & 1)) ||
                (ins.op == OP_BREAK && fn->block))
                return rn_vm_unwind(L, f, ins, stack[top - 1]);
            *out = stack[top - 1];
            return true;
        default:
            return rn_vm_bad(L);
        }

    push:
        if (top == RN_STACK_MAX) return rn_fail(L, RN_LIMIT, "VM stack overflow");
        stack[top] = result;
        L->top = top + 1;
        continue;

    failed:
        if (!rn_vm_rescue(L, &handlers, &pc)) return false;
    }
}
