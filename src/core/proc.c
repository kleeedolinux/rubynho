#include "core.h"

static bool no_args(rn_State *L, int argc)
{
    return argc == 0 || rn_fail(L, RN_ARGUMENT,
        "wrong number of arguments (given %d, expected 0)", argc);
}

bool rn_core_proc(RN_METHOD_ARGS)
{
    if (recv.type == RN_PROC || recv.type == RN_NATIVE || recv.type == RN_FUNCTION) {
        if (rn_name_is(name, "call") || rn_name_is(name, "[]") ||
            rn_name_is(name, "yield") || rn_name_is(name, "===")) {
            if (recv.type == RN_NATIVE)
                return rn_invoke_native(L, recv.as.native, argc, argv, out);
            if (recv.type == RN_FUNCTION)
                return rn_execute(L, recv.as.fn, L->main, L->object_class, NULL,
                                  argc, argv, block, out);
            return rn_call_proc(L, recv, argc, argv, out);
        }
    }
    if (recv.type == RN_PROC) {
        const Function *fn = recv.as.proc->fn;
        if (rn_name_is(name, "arity")) {
            if (!no_args(L, argc)) return false;
            /* Optional positional arguments only affect a lambda's arity.
             * A rest parameter makes either kind of closure variadic. */
            bool variadic = fn->has_rest || (!fn->block &&
                (fn->arity != fn->min_arity || (fn->keywords && !fn->keyword_required)));
            int64_t required = (int64_t)fn->min_arity + (int64_t)fn->keyword_required;
            *out = rn_int(variadic ? -required - 1 : required);
            return true;
        }
        if (rn_name_is(name, "lambda?") || rn_name_is(name, "to_proc")) {
            if (!no_args(L, argc)) return false;
            *out = rn_name_is(name, "to_proc") ? recv : rn_bool(!fn->block);
            return true;
        }
    }

    if (rn_name_is(name, "block_given?") || rn_name_is(name, "iterator?")) {
        if (!no_args(L, argc)) return false;
        /* This query belongs to the enclosing method, even if the query
         * itself received a block. Nested closures capture that same block. */
        *out = rn_bool(L->frame && L->frame->block.type == RN_PROC);
        return true;
    }
    if (rn_name_is(name, "lambda") || rn_name_is(name, "proc")) {
        if (!no_args(L, argc)) return false;
        if (block.type != RN_PROC)
            return rn_fail(L, RN_ARGUMENT, "tried to create Proc object without a block");
        *out = block;
        return true;
    }
    bool tap = rn_name_is(name, "tap");
    if (tap || rn_name_is(name, "then") || rn_name_is(name, "yield_self")) {
        if (!no_args(L, argc)) return false;
        /* Dispatch keeps the receiver and block rooted throughout the yield. */
        if (!rn_call_proc(L, block, 1, &recv, out)) return false;
        if (tap) *out = recv;
        return true;
    }
    return false;
}
