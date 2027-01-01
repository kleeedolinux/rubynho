#include "vm.h"
#include "numeric/small.h"

/* A call through an unmetered, immutable site has already resolved this
 * name for this class. Only sends of the same name to the very same self
 * can reuse that resolution. No fields, implicit conversions, allocations,
 * externally visible stores or other calls are allowed in the plan. */
enum { RECUR_CODE = 64, RECUR_WORK = 2048, RECUR_RESULTS = 16 };

bool rn_vm_recursive_plan(const Function *fn, const String *name)
{
    if (fn->arity != 1 || fn->count > RECUR_CODE || name->len >= 64) return false;
    unsigned sends = 0;
    for (size_t i = 0; i < fn->count; ++i) {
        Insn op = fn->code[i];
        if (op.flags || (op.op != OP_SEND && op.b)) return false;
        switch (op.op) {
        case OP_NIL: case OP_POP: case OP_SELF: case OP_RETURN:
        case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD:
        case OP_EQ: case OP_NE: case OP_LT: case OP_LE: case OP_GT: case OP_GE:
            break;
        case OP_GET_LOCAL:
            if (op.a) return false;
            break;
        case OP_CONST:
            if (op.a >= fn->const_count || fn->constants[op.a].type != RN_INTEGER)
                return false;
            break;
        case OP_JUMP: case OP_JUMP_TRUE: case OP_JUMP_FALSE:
            if (op.a >= fn->count || (op.op == OP_JUMP && op.a <= i)) return false;
            break;
        case OP_SEND: {
            if (op.b != 1 || op.a >= fn->const_count) return false;
            Value key = fn->constants[op.a];
            if (key.type != RN_SYMBOL || !key.as.str || !key.as.str->frozen ||
                key.as.str->len != name->len ||
                memcmp(name->data, key.as.str->data, name->len)) return false;
            ++sends;
            break;
        }
        default: return false;
        }
    }
    return sends != 0;
}

/* Each cached result includes the *logical* resources of its entire subtree,
 * relative to the caller's stack top just after pushing receiver and arg. */
typedef struct {
    uint32_t cost, calls;
    uint16_t peak;
    uint8_t height;
} RecurUsage;
typedef struct { int64_t arg, result; RecurUsage usage; } RecurResult;
typedef struct {
    uint32_t start, calls;
    uint16_t base, peak;
    uint8_t pc, height;
} RecurFrame;

/* The unused end of the value stack is scratch space. Keep L->top and all
 * VM-visible state intact until the root succeeds. No C recursion and no
 * heap allocation. A guard miss replays the original call for exact errors,
 * promotion, rescue, stack checks or partially exhausted work budgets. */
bool rn_vm_recursive(rn_State *L, const Function *fn, const Value *args,
                     size_t pc, unsigned prefix, Value *out)
{
    if (args[1].type != RN_INTEGER || L->depth >= L->config.call_limit ||
        L->top >= RN_STACK_MAX || L->stats.memory_used >= L->gc_threshold) return false;
    RecurFrame frames[RN_MAX_DEPTH];
    RecurResult saved[RECUR_RESULTS];
    uint32_t valid = 0;
    unsigned depth = 1;
    Value *stack = L->stack;
    size_t sp = L->top;
    uint32_t left = L->remaining > UINT32_MAX ? UINT32_MAX : (uint32_t)L->remaining;
    /* The caller already tested the first condition. Its two operands
     * fit the checked peak of the original conditional return plan. */
    if (left < prefix || pc >= fn->count) return false;
    frames[0] = (RecurFrame){left, 1, (uint16_t)sp, 3, (uint8_t)pc, 1};
    left -= prefix;
    stack[sp++] = args[1];

    for (unsigned step = 0; step < RECUR_WORK; ++step) {
        RecurFrame *f = &frames[depth - 1];
        if (!left || f->pc >= fn->count ||
            atomic_load_explicit(&L->interrupted, memory_order_relaxed)) return false;
        --left;
        const Insn op = fn->code[f->pc++];
        size_t count = sp - f->base - 1;
        Value value;
        RecurUsage usage;
        switch (op.op) {
        case OP_NIL: value = rn_nil(); break;
        case OP_SELF: value = args[0]; break;
        case OP_CONST: value = fn->constants[op.a]; break;
        case OP_GET_LOCAL: value = stack[f->base]; break;
        case OP_POP:
            if (!count) return false;
            --sp;
            continue;
        case OP_JUMP:
            f->pc = (uint8_t)op.a;
            continue;
        case OP_JUMP_TRUE: case OP_JUMP_FALSE:
            if (!count) return false;
            if (rn_truthy(stack[--sp]) == (op.op == OP_JUMP_TRUE))
                f->pc = (uint8_t)op.a;
            continue;
        case OP_SEND: {
            if (count < 2 || stack[sp - 2].type != RN_OBJECT ||
                stack[sp - 2].as.instance != args->as.instance ||
                stack[sp - 1].type != RN_INTEGER || depth >= RN_MAX_DEPTH ||
                L->depth + depth >= L->config.call_limit) return false;
            int64_t arg = stack[sp - 1].as.i;
            unsigned slot = (unsigned)arg % RECUR_RESULTS;
            const RecurResult *hit = &saved[slot];
            if ((valid & (1u << slot)) && hit->arg == arg) {
                usage = hit->usage;
                if (usage.cost > left || usage.peak > RN_STACK_MAX - sp ||
                    L->depth + depth + usage.height > L->config.call_limit) return false;
                left -= usage.cost;
                value = rn_int(hit->result);
                goto merge;
            }
            if (sp >= RN_STACK_MAX) return false;
            frames[depth++] = (RecurFrame){left, 1, (uint16_t)sp, 1, 0, 1};
            stack[sp++] = rn_int(arg);
            continue;
        }
        case OP_RETURN: {
            if (!count || stack[sp - 1].type != RN_INTEGER) return false;
            value = stack[sp - 1];
            usage = (RecurUsage){f->start - left, f->calls, f->peak, f->height};
            if (!--depth) {
                L->remaining -= usage.cost;
                L->stats.instructions += usage.cost;
                L->stats.inlined_calls += usage.calls;
                L->stats.cache_hits += usage.calls - 1;
                L->stats.specialized_ops += usage.cost;
                *out = value;
                return true;
            }
            sp = f->base;
            int64_t arg = stack[sp].as.i;
            unsigned slot = (unsigned)arg % RECUR_RESULTS;
            saved[slot] = (RecurResult){arg, value.as.i, usage};
            valid |= 1u << slot;
            f = &frames[depth - 1];
        }
        merge: {
            /* A whole child tree can be reused at a different depth or
             * with more live operands. Propagate both high-water marks. */
            size_t peak = sp - f->base + usage.peak;
            if (peak > f->peak) f->peak = (uint16_t)peak;
            if (usage.height >= f->height) f->height = usage.height + 1;
            f->calls += usage.calls;
            stack[sp - 2] = value;
            --sp;
            continue;
        }
        default:
            if (count < 2 || stack[sp - 2].type != RN_INTEGER ||
                stack[sp - 1].type != RN_INTEGER ||
                !num_small((Op)op.op, stack[sp - 2].as.i, stack[sp - 1].as.i, &value))
                return false;
            stack[sp - 2] = value;
            --sp;
            continue;
        }
        if (sp >= RN_STACK_MAX) return false;
        stack[sp++] = value;
        if (sp - f->base > f->peak) f->peak = (uint16_t)(sp - f->base);
    }
    return false;
}
