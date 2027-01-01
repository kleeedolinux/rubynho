#include "core.h"

/* Only Ruby-level failures belong to this hierarchy. Guest code cannot
 * manufacture, clear or rescue the host's resource-limit statuses. */
static bool exception_status(rn_State *L, Class *klass, rn_Status *status)
{
    *status = RN_RUNTIME;
    for (Class *c = klass; c; c = c->super) {
        if (!rn_charge(L, 1)) return false;
        if (c == L->exception_class) return true;
        if (rn_name_is(c->name, "ArgumentError")) *status = RN_ARGUMENT;
        else if (rn_name_is(c->name, "ZeroDivisionError")) *status = RN_ZERO_DIVISION;
        else if (rn_name_is(c->name, "TypeError")) *status = RN_TYPE;
        else if (rn_name_is(c->name, "RangeError")) *status = RN_RANGE;
        else if (rn_name_is(c->name, "NameError")) *status = RN_NAME;
        else if (rn_name_is(c->name, "KeyError")) *status = RN_KEY;
        else if (*status != RN_KEY && rn_name_is(c->name, "IndexError")) *status = RN_INDEX;
    }
    return false;
}

/* Exception#exception returns self, or a copy with a replacement message.
 * Exception.exception on a class runs its initializer. */
static bool make_exception(rn_State *L, Value target, int argc, const Value *argv, Value *out)
{
    if (target.type == RN_CLASS) {
        String *ctor = rn_string(L, "new", 3);
        if (!ctor) return false;
        return rn_send(L, target, ctor, argc, argv, rn_nil(), out);
    }
    Instance *old = target.as.instance;
    if (!argc || (argv[0].type == RN_OBJECT && old == argv[0].as.instance)) {
        *out = target;
        return true;
    }
    Instance *copy = rn_alloc_obj(L, RN_OBJECT, sizeof *copy);
    if (!copy) return false;
    copy->klass = old->klass;
    if (old->ivars) {
        if (!rn_charge(L, old->ivars->len)) return false;
        copy->ivars = rn_hash(L);
        if (!copy->ivars) return false;
        for (size_t i = 0; i < old->ivars->len; ++i) {
            const Entry *e = &old->ivars->entries[i];
            if (!rn_hash_set(L, copy->ivars, e->key, e->value)) return false;
        }
    }
    *out = rn_obj(RN_OBJECT, copy);
    String *key = rn_string(L, "@message", 8);
    return key && rn_set_ivar(L, *out, key, argv[0]);
}

static bool raise_exception(rn_State *L, Value exception)
{
    rn_Status status;
    if (exception.type != RN_OBJECT ||
        !exception_status(L, exception.as.instance->klass, &status))
        return rn_fail(L, RN_TYPE, "exception object expected");

    String *key = rn_string(L, "@message", 8);
    Value message;
    if (!key || !rn_get_ivar(L, exception, key, &message)) return false;

    /* Keep the original object for rescue. The bounded C diagnostic can
     * truncate long messages and cannot represent embedded NUL bytes. */
    L->pending_exception = exception;
    String *s = message.type == RN_NIL ? exception.as.instance->klass->name :
                message.type == RN_STRING ? message.as.str : rn_format(L, message, false);
    return s && rn_fail(L, status, "%.511s", s->data);
}

/* Normalize a user-supplied backtrace without exposing native stack data. */
static bool trace(rn_State *L, Value exception, const Value *input, Value *out)
{
    String *key = rn_string(L, "@backtrace", 10);
    if (!key) return false;
    if (!input) return rn_get_ivar(L, exception, key, out);
    Value value = *input;
    if (value.type == RN_STRING) {
        Array *lines = rn_array(L, 1);
        if (!lines || !rn_array_push(L, lines, value)) return false;
        value = rn_obj(RN_ARRAY, lines);
    } else if (value.type == RN_ARRAY) {
        Array *lines = value.as.array;
        if (!rn_charge(L, lines->len)) return false;
        for (size_t i = 0; i < lines->len; ++i) {
            if (lines->items[i].type != RN_STRING)
                return rn_fail(L, RN_TYPE, "expected an array of strings");
        }
    } else if (value.type != RN_NIL) {
        return rn_fail(L, RN_TYPE, "expected an array of strings");
    }
    *out = value;
    return rn_set_ivar(L, exception, key, value);
}

bool rn_core_exception(RN_METHOD_ARGS)
{
    (void)block;
    bool raising = rn_name_is(name, "raise") || rn_name_is(name, "fail");
    bool set = rn_name_is(name, "set_backtrace");
    bool backtrace = set || rn_name_is(name, "backtrace");
    if (!raising && !backtrace && !rn_name_is(name, "exception")) return false;
    if (raising && !argc) return rn_fail(L, RN_RUNTIME, "%s", "");

    Value target = raising ? argv[0] : recv;
    if (raising && argc == 1 && target.type == RN_STRING) {
        String *s = target.as.str;
        if (s->len <= 300 && !memchr(s->data, 0, s->len))
            return rn_fail(L, RN_RUNTIME, "%s", s->data);
        String *key = rn_string(L, "RuntimeError", 12);
        if (!key || !rn_get_const(L, NULL, key, &target)) return false;
        if (target.type != RN_CLASS) return rn_fail(L, RN_TYPE, "expected RuntimeError class");
    } else if (raising) {
        argc--;
        argv++;
    }

    Class *klass = target.type == RN_CLASS ? target.as.klass :
                   target.type == RN_OBJECT ? target.as.instance->klass : NULL;
    rn_Status status;
    if (!exception_status(L, klass, &status))
        return raising && rn_fail(L, RN_TYPE, "exception class/object expected");
    if (backtrace) {
        if (target.type != RN_OBJECT) return false;
        if (argc != (int)set) return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
        return trace(L, target, set ? argv : NULL, out);
    }
    if (argc > (raising ? 2 : 1))
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
    Value exception;
    if (!make_exception(L, target, argc != 0, argv, &exception)) return false;
    if (argc == 2 && exception.type == RN_OBJECT) {
        Value ignored;
        if (!trace(L, exception, argv + 1, &ignored)) return false;
    }
    if (raising) return raise_exception(L, exception);
    *out = exception;
    return true;
}
