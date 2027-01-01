#include "object.h"

bool rn_define(rn_State *L, Class *owner, Value recv, Function *fn, bool singleton)
{
    if (!fn || !fn->name) return rn_fail(L, RN_NAME, "anonymous method");
    if (!owner) owner = L->object_class;
    if (owner->origin) owner = owner->origin;
    Hash **slot = &owner->methods;
    if (singleton) {
        if (recv.type == RN_CLASS) slot = &recv.as.klass->singleton;
        else if (recv.type == RN_OBJECT) slot = &recv.as.instance->singleton;
        else return rn_fail(L, RN_TYPE, "cannot define singleton method on this receiver");
    }
    if (!*slot && !(*slot = rn_hash(L))) return false;
    return rn_table_set(L, *slot, fn->name, rn_obj(RN_FUNCTION, fn));
}

bool obj_is_a(rn_State *L, Value recv, Class *klass)
{
    for (Class *at = rn_class_of(L, recv); at; at = at->super) {
        if (at == klass || at->origin == klass) return true;
        if (!rn_charge(L, 1)) break;
    }
    return false;
}

/* The first entry wins. A false sentinel created by undef_method stops
 * the walk before any inherited definition or built-in can be reached. */
static bool search(rn_State *L, Class *start, bool singleton, String *name,
                   Class **owner, Value *method)
{
    size_t cost = name->len / 64;
    unsigned steps = 0;
    for (Class *at = start; at; at = at->super) {
        /* The send instruction pays for short walks. Meter longer walks
         * in batches, and charge for long keys before comparing bytes. */
        if (++steps == 8) {
            if (!rn_charge(L, 8)) return false;
            steps = 0;
        }
        Hash *table = singleton ? at->singleton : at->methods;
        if (!table || !table->len) continue;
        if (cost && !rn_charge(L, cost)) return false;
        Value found = rn_table_get(table, name);
        if (found.type != RN_NIL) {
            *owner = at;
            *method = found;
            return true;
        }
    }
    return false;
}

bool obj_lookup(rn_State *L, Value recv, String *name, Class **owner, Value *method)
{
    Class *klass = rn_class_of(L, recv);
    if (recv.type == RN_OBJECT && recv.as.instance->singleton) {
        if (name->len >= 64 && !rn_charge(L, name->len / 64)) return false;
        Value found = rn_table_get(recv.as.instance->singleton, name);
        if (found.type != RN_NIL) {
            *owner = klass;
            *method = found;
            return true;
        }
    } else if (recv.type == RN_CLASS) {
        if (search(L, recv.as.klass, true, name, owner, method)) return true;
        if (L->status != RN_OK) return false;
    }
    if (recv.type == RN_CLASS || !name->frozen ||
        (recv.type == RN_OBJECT && recv.as.instance->singleton))
        return search(L, klass, false, name, owner, method);

    /* Only immutable names are candidates. Keep expensive ancestry walks
     * on the metered path so a cache hit can never reduce their charge. */
    DispatchEntry *cache = &L->dispatch[name->hash % (sizeof L->dispatch / sizeof *cache)];
    if (cache->klass == klass && cache->name == name) {
        if (!cache->owner) return false;
        *owner = cache->owner;
        *method = cache->method;
        return true;
    }
    uint64_t budget = L->remaining;
    bool found = search(L, klass, false, name, owner, method);
    if (L->status == RN_OK && L->remaining == budget)
        *cache = (DispatchEntry){klass, found ? *owner : NULL, name,
                                 found ? *method : rn_nil()};
    return found;
}

bool obj_invoke(rn_State *L, Value recv, Class *owner, Value method,
                int argc, const Value *argv, Value block, Value *out)
{
    switch (method.type) {
    case RN_FUNCTION:
        return rn_execute(L, method.as.fn, recv, owner, NULL, argc, argv, block, out);
    case RN_NATIVE:
        return rn_invoke_native(L, method.as.native, argc, argv, out);
    case RN_SYMBOL:
        if (argc != 0) return rn_fail(L, RN_ARGUMENT, "reader expects no arguments");
        return rn_get_ivar(L, recv, method.as.str, out);
    case RN_STRING:
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "writer expects one argument");
        *out = argv[0];
        return rn_set_ivar(L, recv, method.as.str, *out);
    default:
        return rn_fail(L, RN_NAME, "undefined method");
    }
}

bool rn_super(rn_State *L, Class *owner, Value recv, String *name,
              int argc, const Value *argv, Value block, Value *out)
{
    if (!owner || !name) return rn_fail(L, RN_NAME, "super outside method");
    Class *start = owner->super;
    bool singleton = false;
    if (recv.type == RN_CLASS) {
        if (!recv.as.klass) return rn_fail(L, RN_TYPE, "invalid class receiver");
        /* Class methods follow the receiving class's singleton ancestry.
         * A method defined on Class itself follows normal inheritance. */
        for (Class *at = recv.as.klass; at; at = at->super) {
            if (at == owner) { singleton = true; break; }
            if (!rn_charge(L, 1)) return false;
        }
    } else if (recv.type == RN_OBJECT && recv.as.instance->singleton && L->frame) {
        Value own = rn_table_get(recv.as.instance->singleton, name);
        if (own.type == RN_FUNCTION && own.as.fn == L->frame->fn)
            start = recv.as.instance->klass;
    }
    Value method;
    Class *next;
    if (search(L, start, singleton, name, &next, &method))
        return obj_invoke(L, recv, next, method, argc, argv, block, out);
    if (L->status != RN_OK) return false;
    if (recv.type == RN_CLASS && recv.as.klass->module && rn_name_is(name, "included")) {
        *out = rn_nil();
        return argc == 1 || rn_fail(L, RN_ARGUMENT, "expected one argument");
    }
    if (rn_name_is(name, "initialize")) {
        if (obj_exception_method(L, recv, name, argc, argv, block, out)) return true;
        if (L->status != RN_OK) return false;
        *out = rn_nil();
        return !argc || rn_fail(L, RN_ARGUMENT, "expected no arguments");
    }
    return rn_fail(L, RN_NAME, "no superclass method %.200s", name->data);
}
