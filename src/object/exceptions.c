#include "object.h"

bool obj_exception_method(RN_METHOD_ARGS)
{
    (void)block;
    if (recv.type != RN_OBJECT) return false;
    bool initialize = rn_name_is(name, "initialize");
    bool message = rn_name_is(name, "message");
    bool read_key = rn_name_is(name, "key");
    bool matchee = rn_name_is(name, "matchee");
    if (read_key || matchee) {
        if (!obj_is_a(L, recv, L->pattern_key_error)) return false;
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        Fields *fields = recv.as.instance->ivars;
        const char *wanted = read_key ? "@key" : "@matchee";
        if (fields && fields->large) {
            if (rn_hash_find_bytes(fields->large, wanted, strlen(wanted), RN_SYMBOL, out))
                return true;
        } else if (fields) {
            for (size_t i = 0; i < fields->len; ++i)
                if (rn_name_is(fields->entries[i].name, wanted)) {
                    *out = fields->entries[i].value;
                    return true;
                }
        }
        return rn_fail(L, RN_ARGUMENT, read_key ? "no key is available" : "no matchee is available");
    }
    if (!initialize && !message && !rn_name_is(name, "to_s")) return false;

    /* Use the original ancestry even if the script reassigns Exception. */
    Class *klass = recv.as.instance->klass;
    Class *base = klass;
    while (base && base != L->exception_class) {
        if (!rn_charge(L, 1)) return false;
        base = base->super;
    }
    if (!base) return false;
    if (argc > (initialize ? 1 : 0))
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");

    if (message) {
        /* A subclass may override to_s, which message must honor. */
        String *to_s = rn_string(L, "to_s", 4);
        if (!to_s) return false;
        Class *owner;
        Value method;
        if (obj_lookup(L, recv, to_s, &owner, &method))
            return obj_invoke(L, recv, owner, method, 0, NULL, rn_nil(), out);
        if (L->status != RN_OK) return false;
    }

    String *key = rn_string(L, "@message", 8);
    if (!key) return false;
    if (initialize) {
        *out = recv;
        return rn_set_ivar(L, recv, key, argc ? argv[0] : rn_nil());
    }

    Value value;
    if (!rn_get_ivar(L, recv, key, &value)) return false;
    if (value.type == RN_NIL) {
        if (!rn_charge(L, klass->name->len)) return false;
        *out = rn_str(L, klass->name->data, klass->name->len);
    }
    else if (value.type == RN_STRING) *out = value;
    else *out = rn_obj(RN_STRING, rn_format(L, value, false));
    return out->type == RN_STRING;
}
