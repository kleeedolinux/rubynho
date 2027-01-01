#include "object.h"

/* An inclusion node shares the module's method and constant tables but
 * owns its super link. A method can therefore use super in different classes
 * without updating the module or copying method bodies. */
static Class *proxy(rn_State *L, Class *mod, Class *next)
{
    if (!mod->methods && !(mod->methods = rn_hash(L))) return NULL;
    if (!mod->constants && !(mod->constants = rn_hash(L))) return NULL;
    Class *node = rn_alloc_obj(L, RN_CLASS, sizeof(*node));
    if (!node) return NULL;
    node->module = true;
    node->name = mod->name;
    node->origin = mod;
    node->super = next;
    node->methods = mod->methods;
    node->constants = mod->constants;
    /* A stale hint after rollback or collection only incurs a scan. */
    mod->included = true;
    return node;
}

/* Reopening a module can change the ancestry of every class that includes
 * it. Record each insertion until we know the full update fits the budget. */
typedef struct Edit {
    Class *before;
    struct Edit *prev;
} Edit;

static bool insert_chain(rn_State *L, Class *host, Class *mod, Edit **edits)
{
    Class *cursor = host;
    for (Class *m = mod; m; m = m->super) {
        if (!rn_charge(L, 1)) return false;
        Class *origin = m->origin ? m->origin : m;
        if (origin == host || origin == host->origin)
            return rn_fail(L, RN_ARGUMENT, "cyclic include detected");

        /* Skip duplicates, keeping a common dependency in its original
         * position. Never insert below a real superclass. */
        bool local = true;
        Class *existing = host->super;
        for (; existing; existing = existing->super) {
            if (!rn_charge(L, 1)) return false;
            if (!existing->origin) local = false;
            if (existing->origin == origin) break;
        }
        if (existing) {
            if (m == mod) return true;
            if (local) cursor = existing;
            continue;
        }
        Class *node = proxy(L, origin, cursor->super);
        if (!node) return false;
        Edit *entry = rn_resize(L, NULL, 0, sizeof(*entry));
        if (!entry) return false;
        *entry = (Edit){cursor, *edits};
        *edits = entry;
        rn_gc_preserve(L, rn_obj(RN_CLASS, cursor->super));
        cursor->super = node;
        cursor = node;
    }
    return true;
}

bool obj_mixin(rn_State *L, Class *owner, Class *mod)
{
    Edit *edits = NULL;
    bool ok = insert_chain(L, owner, mod, &edits);
    /* Only a module previously included elsewhere may have proxies to
     * update. No safe points or Ruby calls occur until publication. */
    if (ok && edits && owner->included) {
        /* While sweeping, a dead object's referents may already be gone. */
        Obj *lists[] = { L->objects, L->gc_pending };
        for (unsigned i = 0; ok && i < 2; ++i) {
            for (Obj *o = lists[i]; o; o = o->next) {
                if (!rn_charge(L, 1)) { ok = false; break; }
                if (i && !o->marked) continue;
                if (o->type == RN_CLASS && ((Class *)o)->origin == owner &&
                    !insert_chain(L, (Class *)o, mod, &edits)) {
                    ok = false;
                    break;
                }
            }
        }
    }
    if (edits) rn_invalidate_dispatch(L);
    while (edits) {
        Edit *entry = edits;
        edits = entry->prev;
        if (!ok) entry->before->super = entry->before->super->super;
        rn_resize(L, entry, sizeof(*entry), 0);
    }
    return ok;
}

static bool module_arg(Value arg)
{
    return arg.type == RN_CLASS && arg.as.klass->module && !arg.as.klass->origin;
}

/* Module#included normally does nothing. Overrides see the published
 * ancestry, even on repeat inclusion. An exception leaves it in place. */
static bool notify_included(rn_State *L, Value mod, Class *host)
{
    if (!mod.as.klass->singleton && !L->module_class->methods) return true;
    String *key = rn_string(L, "included", 8);
    if (!key) return false;
    Class *owner;
    Value method, ignored;
    if (!obj_lookup(L, mod, key, &owner, &method)) return L->status == RN_OK;
    if (owner != mod.as.klass && owner != L->module_class) return true;
    Value target = rn_obj(RN_CLASS, host);
    return obj_invoke(L, mod, owner, method, 1, &target, rn_nil(), &ignored);
}

bool obj_module_method(RN_METHOD_ARGS)
{
    (void)block;
    Class *owner;
    if (recv.type == RN_CLASS) owner = recv.as.klass;
    else if (recv.type == RN_OBJECT && recv.as.instance == L->main.as.instance &&
             rn_name_is(name, "include")) owner = L->object_class;
    else return false;

    if (rn_name_is(name, "include")) {
        if (argc < 1) return rn_fail(L, RN_ARGUMENT, "expected at least one module");
        if (!rn_charge(L, (uint64_t)argc)) return false;
        for (int i = 0; i < argc; ++i)
            if (!module_arg(argv[i])) return rn_fail(L, RN_TYPE, "expected a module");
        for (int i = argc; i > 0; --i) {
            Value mod = argv[i - 1];
            if (!obj_mixin(L, owner, mod.as.klass) || !notify_included(L, mod, owner))
                return false;
        }
        *out = rn_obj(RN_CLASS, owner);
        return true;
    }
    bool check = rn_name_is(name, "include?");
    if (!check && !rn_name_is(name, "included_modules")) return false;
    if (argc != (check ? 1 : 0)) return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
    if (check && !module_arg(argv[0])) return rn_fail(L, RN_TYPE, "expected a module");
    Array *modules = check ? NULL : rn_array(L, 0);
    if (!check && !modules) return false;
    for (Class *c = owner->super; c; c = c->super) {
        if (!rn_charge(L, 1)) return false;
        if (!c->origin) continue;
        if (!check) {
            if (!rn_array_push(L, modules, rn_obj(RN_CLASS, c->origin))) return false;
        } else if (c->origin == argv[0].as.klass) {
            *out = rn_bool(true);
            return true;
        }
    }
    *out = check ? rn_bool(false) : rn_obj(RN_ARRAY, modules);
    return true;
}
