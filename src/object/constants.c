#include "object.h"

/* The host API and Object share one namespace. A nested definition reopens
 * only a local binding, even if an ancestor has a class with the same name. */
static Hash **constants(rn_State *L, Class *owner)
{
    return !owner || owner == L->object_class ? &L->constants : &owner->constants;
}

bool obj_const_find_local(rn_State *L, Class *owner, String *name, Value *out)
{
    Hash *table = *constants(L, owner);
    return table && rn_hash_find(table, rn_obj(RN_SYMBOL, name), out);
}

bool rn_set_const(rn_State *L, Class *owner, String *name, Value value)
{
    Hash **table = constants(L, owner);
    if (!*table && !(*table = rn_hash(L))) return false;
    return rn_table_set(L, *table, name, value);
}

static bool constants_lookup(rn_State *L, Class *owner, String *name, bool scoped, Value *out)
{
    if (!owner) owner = L->object_class;
    if (owner->origin) owner = owner->origin;
    size_t cost = name->len / 64;
    if (cost && !rn_charge(L, cost)) return false;
    if (obj_const_find_local(L, owner, name, out)) return true;
    if (!scoped) {
        for (Class *at = owner->outer; at; at = at->outer) {
            if (!rn_charge(L, cost + 1)) return false;
            if (obj_const_find_local(L, at, name, out)) return true;
        }
    }
    for (Class *at = owner->super; at; at = at->super) {
        /* Object's constants are visible as X in classes, but A::X
         * must not find a top-level X through inheritance. */
        if (scoped && at == L->object_class && at != owner) break;
        if (!rn_charge(L, cost + 1)) return false;
        if (obj_const_find_local(L, at, name, out)) return true;
    }
    if (!scoped && owner->module && obj_const_find_local(L, NULL, name, out)) return true;
    if (scoped && owner != L->object_class && owner->name)
        return rn_fail(L, RN_NAME, "uninitialized constant %.200s::%.200s",
                       owner->name->data, name->data);
    return rn_fail(L, RN_NAME, "uninitialized constant %.200s", name->data);
}

bool rn_get_const(rn_State *L, Class *owner, String *name, Value *out)
{
    return constants_lookup(L, owner, name, false, out);
}

bool rn_get_scoped_const(rn_State *L, Class *owner, String *name, Value *out)
{
    return constants_lookup(L, owner, name, true, out);
}

static String *full_name(rn_State *L, Class *owner, String *name)
{
    if (!owner || owner == L->object_class || !owner->name) return name;
    String *prefix = owner->name;
    if (name->len > SIZE_MAX - 2 || prefix->len > SIZE_MAX - 2 - name->len) {
        rn_fail(L, RN_LIMIT, "class name too long");
        return NULL;
    }
    size_t len = prefix->len + 2 + name->len;
    if (!rn_charge(L, len)) return NULL;
    String *result = rn_string_new(L, len);
    if (!result) return NULL;
    memcpy(result->data, prefix->data, prefix->len);
    memcpy(result->data + prefix->len, "::", 2);
    memcpy(result->data + prefix->len + 2, name->data, name->len);
    rn_string_seal(result);
    return result;
}

bool rn_open_class(rn_State *L, Class *owner, Value super, Function *body,
                   bool module, Class **out)
{
    String *name = body->name;
    bool explicit_super = super.type != RN_NIL;
    if (explicit_super && (module || super.type != RN_CLASS || super.as.klass->module))
        return rn_fail(L, RN_TYPE, "superclass must be a Class");

    Value found;
    if (obj_const_find_local(L, owner, name, &found)) {
        if (found.type != RN_CLASS || found.as.klass->module != module)
            return rn_fail(L, RN_TYPE, "%.200s is not a %s", name->data,
                           module ? "module" : "class");
        if (explicit_super) {
            Class *parent = found.as.klass->super;
            while (parent && parent->origin) {
                if (!rn_charge(L, 1)) return false;
                parent = parent->super;
            }
            if (parent != super.as.klass)
                return rn_fail(L, RN_TYPE, "superclass mismatch for class %.200s", name->data);
        }
        *out = found.as.klass;
        return true;
    }
    Class *parent = explicit_super ? super.as.klass : L->object_class;
    if (parent == L->classes[RN_CLASS])
        return rn_fail(L, RN_TYPE, "can't make subclass of Class");
    Class *klass = rn_alloc_obj(L, RN_CLASS, sizeof(*klass));
    if (!klass) return false;
    klass->name = full_name(L, owner, name);
    klass->super = module ? NULL : parent;
    klass->outer = owner != L->object_class ? owner : NULL;
    klass->module = module;
    if (!klass->name || !rn_set_const(L, owner, name, rn_obj(RN_CLASS, klass))) return false;
    klass->name->frozen = true;
    *out = klass;
    return true;
}
