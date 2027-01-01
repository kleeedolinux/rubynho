#include "vm.h"

static bool check_arity(rn_State *L, const Function *fn, int argc)
{
    if (fn->arity > fn->locals || (fn->keywords && fn->arity == fn->locals) ||
        fn->min_arity > fn->arity ||
        fn->post_count > fn->min_arity || (fn->has_rest && fn->min_arity == fn->arity))
        return rn_vm_bad(L);
    if (fn->block || ((unsigned)argc >= fn->min_arity &&
                      (fn->has_rest || (unsigned)argc <= fn->arity)))
        return true;
    if (fn->has_rest)
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments (given %d, expected %u+)",
                       argc, (unsigned)fn->min_arity);
    if (fn->min_arity == fn->arity)
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments (given %d, expected %u)",
                       argc, (unsigned)fn->arity);
    return rn_fail(L, RN_ARGUMENT, "wrong number of arguments (given %d, expected %u..%u)",
                   argc, (unsigned)fn->min_arity, (unsigned)fn->arity);
}

static Env *new_env(rn_State *L, Env *parent, size_t count)
{
    if (count > (SIZE_MAX - sizeof(Env)) / sizeof(Value)) {
        rn_fail(L, RN_LIMIT, "too many local variables");
        return NULL;
    }
    Env *env = rn_alloc_obj(L, RN_ENV, sizeof(Env) + count * sizeof(Value));
    if (env) {
        env->parent = parent;
        env->count = count;
    }
    return env;
}

/* Slots are laid out as required prefix, optional, rest, required suffix.
 * Missing arguments in a lenient block remain nil. A supplied nil is still
 * counted in 'given', so the bytecode skips that parameter's default. */
static bool bind_args(rn_State *L, const Function *fn, Value *locals,
                      size_t count, const Value *args, size_t *given)
{
    if (fn->block && fn->arity > 1 && count == 1 && args[0].type == RN_ARRAY) {
        Array *array = args[0].as.array;
        if (!array) return rn_vm_bad(L);
        count = array->len;
        args = array->items;
    }
    if (!fn->has_rest && count > fn->arity) count = fn->arity;
    size_t required = fn->min_arity - fn->post_count;
    size_t post = count > required ? count - required : 0;
    if (post > fn->post_count) post = fn->post_count;
    size_t front = fn->arity - fn->post_count - (size_t)fn->has_rest;
    *given = count - post < front ? count - post : front;
    if (*given) memcpy(locals, args, *given * sizeof(Value));
    if (post) memcpy(locals + fn->arity - fn->post_count,
                     args + count - post, post * sizeof(Value));
    if (fn->has_rest) {
        size_t rest = count - post - *given;
        if (rest && !rn_charge(L, rest)) return false;
        Array *arr = rn_array(L, rest);
        if (!arr) return false;
        if (rest) memcpy(arr->items, args + *given, rest * sizeof(Value));
        arr->len = rest;
        locals[front] = rn_obj(RN_ARRAY, arr);
    }
    return true;
}

bool rn_execute(rn_State *L, Function *fn, Value self, Class *owner, Env *parent,
                int argc, const Value *argv, Value block, Value *out)
{
    if (!fn || !out || argc < 0 || (argc && !argv))
        return rn_fail(L, RN_API, "invalid function invocation");
    /* Only syntactic keywords may fill keyword parameters. Methods with
     * no keyword parameters receive the implicit hash as a positional. */
    bool supplied = argc && L->keyword_slot == &argv[argc - 1];
    if (supplied && fn->reject_keywords)
        return rn_fail(L, RN_ARGUMENT, "no keywords accepted");
    bool keywords = supplied && fn->keywords;
    if (keywords) --argc;
    if (!check_arity(L, fn, argc) || !rn_enter(L)) return false;

    const size_t top = L->top, base = L->base;
    Env *env = NULL;
    Value *locals;
    bool ok = false;
    if (fn->captures) {
        env = new_env(L, parent, fn->locals);
        if (!env) goto done;
        locals = env->values;
    } else {
        /* Locals that cannot escape live below the operand stack. */
        if (top > RN_STACK_MAX || fn->locals > RN_STACK_MAX - top) {
            rn_fail(L, RN_LIMIT, "local variable stack exhausted");
            goto done;
        }
        locals = L->stack + top;
        L->top += fn->locals;
        if (fn->locals) memset(locals, 0, fn->locals * sizeof(Value));
    }

    size_t given;
    if (!bind_args(L, fn, locals, (size_t)argc, argv, &given)) goto done;
    if (keywords) locals[fn->arity] = argv[argc];
    Frame frame = {
        .fn = fn, .env = env ? env : parent, .owner = owner,
        .self = self, .block = block,
        .base = L->top, .prev = L->frame
    };
    L->frame = &frame;
    L->base = frame.base;
    ok = rn_vm_run(L, &frame, locals, given, out);
    if (!ok && env) ok = rn_vm_catch(L, rn_obj(RN_ENV, env), out);
    L->frame = frame.prev;
done:
    L->top = top;
    L->base = base;
    rn_leave(L);
    return ok;
}
