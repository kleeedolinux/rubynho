#include "api.h"

int rn_error(rn_State *L, const char *message) {
    if (L && L->status == RN_OK) {
        /* The host may pass a pointer into the previous diagnostic. */
        char copy[sizeof L->error];
        size_t n = 0;
        if (!message) message = "native callback error";
        while (n + 1 < sizeof copy && message[n]) ++n;
        memcpy(copy, message, n);
        copy[n] = '\0';
        rn_fail(L, RN_RUNTIME, "%s", copy);
    }
    return -1;
}

static bool invoke_callback(rn_State *L, rn_CFunction fn, const Value *receiver,
                            int argc, const Value *argv, Value *out) {
    if (!fn || argc < 0 || (!argv && argc))
        return rn_fail(L, RN_API, "invalid native call");
    size_t extra = receiver ? 2 : 0, room = RN_STACK_MAX - L->top;
    if (room < extra || (size_t)argc > room - extra)
        return rn_fail(L, RN_LIMIT, "native argument stack limit exceeded");
    if (!rn_enter(L)) return false;

    /* Pin a method receiver below the callback's window even if the
     * callback clears all its visible slots and collects. */
    size_t base = L->base, top = L->top;
    if (argc) memmove(L->stack + top + extra, argv, (size_t)argc * sizeof(Value));
    if (receiver) {
        L->stack[top] = *receiver;
        L->stack[top + 1] = *receiver;
    }
    L->base = top + (receiver != NULL);
    L->top += extra + (size_t)argc;
    bool previous = L->callback_keywords;
    L->callback_keywords = argc && L->keyword_slot == &argv[argc - 1];
    int results = fn(L);
    L->callback_keywords = previous;
    if (L->status == RN_OK) {
        if (results == 0) *out = rn_nil();
        else if (results == 1 && L->top > L->base) *out = L->stack[L->top - 1];
        else rn_fail(L, RN_API, "invalid native result count");
    }
    L->top = top;
    L->base = base;
    rn_leave(L);
    return L->status == RN_OK;
}

bool rn_invoke_native(rn_State *L, rn_CFunction fn, int argc, const Value *argv, Value *out) {
    return invoke_callback(L, fn, NULL, argc, argv, out);
}

bool rn_invoke_usermethod(rn_State *L, Value receiver, rn_CFunction fn, int argc,
                          const Value *argv, Value *out) {
    return invoke_callback(L, fn, &receiver, argc, argv, out);
}

bool rn_begin_call(rn_State *L) {
    if (L->writing) return rn_fail(L, RN_API, "writer cannot reenter its state");
    rn_clearerror(L);
    if (L->status != RN_OK) return false;
    if (L->busy == 0) {
        L->remaining = L->config.instruction_limit;
        L->output_used = 0;
    }
    ++L->busy;
    rn_safepoint(L);
    return true;
}

rn_Status rn_loadbuffer(rn_State *L, const char *source, size_t len, const char *name) {
    if (!L) return RN_API;
    if (!rn_begin_call(L)) return L->status;
    size_t top = L->top;
    if (!source) rn_fail(L, RN_API, "null source");
    else if (len > RN_SOURCE_MAX) rn_fail(L, RN_LIMIT, "source size limit exceeded");
    else if (L->top >= RN_STACK_MAX) rn_fail(L, RN_LIMIT, "stack limit exceeded");
    else if (memchr(source, 0, len)) rn_fail(L, RN_SYNTAX, "%s: NUL byte in source", name ? name : "(eval)");
    else {
        Function *fn = rn_charge(L, 0) ? rn_compile(L, source, len, name ? name : "(eval)") : NULL;
        if (!fn && L->status == RN_OK) rn_fail(L, RN_SYNTAX, "compilation failed");
        L->top = top;
        if (fn && L->status == RN_OK) rn_push(L, rn_obj(RN_FUNCTION, fn));
    }
    --L->busy;
    return L->status;
}

rn_Status rn_loadstring(rn_State *L, const char *source) {
    return rn_loadbuffer(L, source, source ? strlen(source) : 0, NULL);
}

static bool invoke(rn_State *L, Value fn, int nargs, const Value *args, Value *out) {
    switch (fn.type) {
    case RN_FUNCTION:
        return rn_execute(L, fn.as.fn, L->main, L->object_class, NULL, nargs, args, rn_nil(), out);
    case RN_PROC:
        return rn_call_proc(L, fn, nargs, args, out);
    case RN_NATIVE:
        return rn_invoke_native(L, fn.as.native, nargs, args, out);
    default:
        return rn_fail(L, RN_TYPE, "expected a callable");
    }
}

typedef enum { CALL_VALUE, CALL_NAME, CALL_SYMBOL } CallKind;

static rn_Status call(rn_State *L, CallKind kind, const char *method, int index,
                      int nargs, bool keywords) {
    if (!L) return RN_API;
    if (!rn_begin_call(L)) return L->status;
    const Value *key = kind == CALL_SYMBOL ? rn_api_at(L, index) : NULL;
    if (nargs < (keywords ? 1 : 0) || nargs >= rn_gettop(L) ||
        (kind == CALL_NAME && (!method || !*method))) {
        rn_fail(L, RN_API, "invalid call arguments");
    } else if (kind == CALL_SYMBOL && (!key || key >= L->stack + (L->top - (size_t)nargs - 1))) {
        rn_fail(L, RN_API, "expected method index below receiver");
    } else if (key && key->type != RN_SYMBOL) {
        rn_fail(L, RN_TYPE, "expected Symbol at method index %d", index);
    } else if (key && !key->as.str->len) {
        rn_fail(L, RN_API, "empty method name");
    } else {
        size_t pos = L->top - (size_t)nargs - 1;
        Value target = L->stack[pos], result = rn_nil();
        const Value *args = L->stack + pos + 1;
        bool ok = rn_charge(L, 0);
        const Value *saved = L->keyword_slot;
        L->keyword_slot = NULL;
        if (ok && keywords) {
            const Value *last = &args[nargs - 1];
            if (last->type != RN_HASH)
                ok = rn_fail(L, RN_TYPE, "expected a final Hash for keyword arguments");
            else if (last->as.hash->len) L->keyword_slot = last;
            else --nargs;
        }
        if (ok && key) {
            /* The Symbol remains a root even if the callee clears its frame. */
            ok = rn_send(L, target, key->as.str, nargs, args, rn_nil(), &result);
        } else if (ok && kind == CALL_NAME) {
            /* Method names allocated here need a root during nested Ruby calls. */
            String *name = rn_string(L, method, strlen(method));
            ok = name && rn_push(L, rn_obj(RN_STRING, name))
                 && rn_send(L, target, name, nargs, args, rn_nil(), &result);
        } else if (ok) {
            ok = invoke(L, target, nargs, args, &result);
        }
        L->keyword_slot = saved;
        L->top = pos;
        if (!ok && L->status == RN_OK) rn_fail(L, RN_RUNTIME, "call failed");
        if (ok && L->status == RN_OK) rn_push(L, result);
    }
    --L->busy;
    return L->status;
}

rn_Status rn_pcall(rn_State *L, int nargs) {
    return call(L, CALL_VALUE, NULL, 0, nargs, false);
}

rn_Status rn_callmethod(rn_State *L, const char *name, int nargs) {
    return call(L, CALL_NAME, name, 0, nargs, false);
}

rn_Status rn_callmethodat(rn_State *L, int index, int nargs) {
    return call(L, CALL_SYMBOL, NULL, index, nargs, false);
}

rn_Status rn_pcallkw(rn_State *L, int nargs) {
    return call(L, CALL_VALUE, NULL, 0, nargs, true);
}

rn_Status rn_callmethodkw(rn_State *L, const char *name, int nargs) {
    return call(L, CALL_NAME, name, 0, nargs, true);
}

rn_Status rn_callmethodatkw(rn_State *L, int index, int nargs) {
    return call(L, CALL_SYMBOL, NULL, index, nargs, true);
}

bool rn_haskeywords(const rn_State *L) {
    return L && L->callback_keywords;
}

rn_Status rn_evalbuffer(rn_State *L, const char *source, size_t len, const char *name) {
    rn_Status status = rn_loadbuffer(L, source, len, name);
    return status == RN_OK ? rn_pcall(L, 0) : status;
}

rn_Status rn_eval(rn_State *L, const char *source) {
    return rn_evalbuffer(L, source, source ? strlen(source) : 0, NULL);
}
