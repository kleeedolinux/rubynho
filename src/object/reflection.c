#include "object.h"

/* Reflection walks the same user-defined method tables as dispatch. The
 * C handlers have no Ruby method entries. A false entry is an undef mask. */
typedef enum {
    REF_INSTANCE, REF_DEFINED, REF_UNDEFINED, REF_METHODS, REF_SINGLETON
} ReflectionKind;

enum {
    REF_PUBLIC = 1, REF_PROTECTED = 2, REF_PRIVATE = 4,
    REF_VISIBLE = REF_PUBLIC | REF_PROTECTED
};

typedef struct {
    const char *name;
    ReflectionKind kind;
    unsigned visibility;
} Reflection;

static const Reflection *reflection_query(Value recv, const String *name)
{
    static const Reflection queries[] = {
        {"methods", REF_METHODS, REF_VISIBLE},
        {"public_methods", REF_METHODS, REF_PUBLIC},
        {"private_methods", REF_METHODS, REF_PRIVATE},
        {"protected_methods", REF_METHODS, REF_PROTECTED},
        {"singleton_methods", REF_SINGLETON, REF_VISIBLE},
        {"instance_methods", REF_INSTANCE, REF_VISIBLE},
        {"public_instance_methods", REF_INSTANCE, REF_PUBLIC},
        {"private_instance_methods", REF_INSTANCE, REF_PRIVATE},
        {"protected_instance_methods", REF_INSTANCE, REF_PROTECTED},
        {"undefined_instance_methods", REF_UNDEFINED, 0},
        {"method_defined?", REF_DEFINED, REF_VISIBLE},
        {"public_method_defined?", REF_DEFINED, REF_PUBLIC},
        {"private_method_defined?", REF_DEFINED, REF_PRIVATE},
        {"protected_method_defined?", REF_DEFINED, REF_PROTECTED}
    };
    if (name->len < 7 || (name->data[name->len - 1] != 's' &&
                          name->data[name->len - 1] != '?')) return NULL;
    for (size_t i = 0; i < sizeof queries / sizeof *queries; ++i) {
        const Reflection *query = &queries[i];
        if (!rn_name_is(name, query->name)) continue;
        if (recv.type != RN_CLASS && query->kind != REF_METHODS &&
            query->kind != REF_SINGLETON) return NULL;
        return query;
    }
    return NULL;
}

bool obj_reflects(Value recv, const String *name)
{
    return reflection_query(recv, name) != NULL;
}

static bool implicit_private(const String *key)
{
    return rn_name_is(key, "initialize") || rn_name_is(key, "initialize_copy") ||
           rn_name_is(key, "initialize_dup") || rn_name_is(key, "initialize_clone") ||
           rn_name_is(key, "respond_to_missing?");
}

/* Aliases retain the underlying method's implicit visibility. A singleton
 * method named initialize, unlike an instance initializer, is public. */
bool obj_method_private(const String *key, Value method)
{
    return implicit_private(key) ||
           (method.type == RN_FUNCTION && implicit_private(method.as.fn->name));
}

static bool method_name(rn_State *L, Value arg, String **out)
{
    if (rn_isstr(arg)) {
        *out = arg.as.str;
        return true;
    }
    String *hook = rn_string(L, "to_str", 6);
    if (!hook) return false;
    Class *owner;
    Value method, converted;
    if (obj_lookup(L, arg, hook, &owner, &method) && rn_truthy(method)) {
        if (!obj_invoke(L, arg, owner, method, 0, NULL, rn_nil(), &converted)) return false;
        if (converted.type == RN_STRING) {
            *out = converted.as.str;
            return true;
        }
    }
    return rn_fail(L, RN_TYPE, "expected a method name as a symbol or string");
}

static bool method_defined(rn_State *L, Class *klass, Value arg, bool inherit,
                           unsigned filter, Value *out)
{
    String *key = NULL;
    if (!method_name(L, arg, &key)) return false;
    /* There are no Ruby calls or GC safe points after name conversion. */
    *out = rn_bool(false);
    for (Class *at = klass; at; at = inherit ? at->super : NULL) {
        if (!rn_charge(L, 1 + key->len / 64)) return false;
        Value method = rn_table_get(at->methods, key);
        if (method.type == RN_NIL) continue;
        if (rn_truthy(method)) {
            unsigned access = obj_method_private(key, method) ? REF_PRIVATE : REF_PUBLIC;
            *out = rn_bool((filter & access) != 0);
        }
        break;
    }
    return true;
}

typedef struct {
    const Reflection *query;
    Array *names;
    Hash *seen;
} MethodList;

static bool collect_methods(rn_State *L, MethodList *list, const Hash *table, bool singleton)
{
    if (!table || !table->len) return true;
    if (!rn_charge(L, table->len)) return false;
    for (size_t i = 0; i < table->len; ++i) {
        const Entry *entry = &table->entries[i];
        Value key = entry->key, method = entry->value;
        if (key.type != RN_SYMBOL) continue;
        /* Reserve each name before filtering. A masked or private method
         * in a child must hide the public definition in the parent. */
        if (list->seen) {
            size_t before = list->seen->len;
            if (!rn_hash_set(L, list->seen, key, rn_nil())) return false;
            if (list->seen->len == before) continue;
        }
        if (list->query->kind == REF_UNDEFINED) {
            if (rn_truthy(method)) continue;
        } else {
            if (!rn_truthy(method)) continue;
            bool private_method = !singleton && obj_method_private(key.as.str, method);
            unsigned access = private_method ? REF_PRIVATE : REF_PUBLIC;
            if (!(access & list->query->visibility)) continue;
        }
        if (!rn_array_push(L, list->names, key)) return false;
    }
    return true;
}

static bool list_methods(rn_State *L, Value recv, const Reflection *query, bool inherit,
                         Value *out)
{
    bool instance = query->kind == REF_INSTANCE || query->kind == REF_UNDEFINED;
    bool singleton_only = query->kind == REF_SINGLETON ||
                          (!instance && !inherit && query->visibility == REF_VISIBLE);
    MethodList list = {query, rn_array(L, 0), NULL};
    if (!list.names) return false;
    if (inherit || (!instance && !singleton_only)) {
        list.seen = rn_hash(L);
        if (!list.seen) return false;
    }
    if (!instance) {
        if (recv.type == RN_OBJECT) {
            if (!collect_methods(L, &list, recv.as.instance->singleton, true)) return false;
        } else if (recv.type == RN_CLASS) {
            /* public_methods(false) still walks inherited class methods.
             * methods(false) and singleton_methods(false) stay local. */
            for (Class *at = recv.as.klass; at; at = at->super) {
                if (!rn_charge(L, 1) || !collect_methods(L, &list, at->singleton, true))
                    return false;
                if (!inherit && singleton_only) break;
            }
        }
    }
    if (!singleton_only) {
        Class *klass = instance ? recv.as.klass : rn_class_of(L, recv);
        for (Class *at = klass; at; at = inherit ? at->super : NULL) {
            if (!rn_charge(L, 1) || !collect_methods(L, &list, at->methods, false))
                return false;
        }
    }
    *out = rn_obj(RN_ARRAY, list.names);
    return true;
}

bool obj_reflection(RN_METHOD_ARGS)
{
    (void)block;
    const Reflection *query = reflection_query(recv, name);
    if (!query) return false;
    if (query->kind == REF_DEFINED) {
        if (argc < 1 || argc > 2) return rn_fail(L, RN_ARGUMENT, "expected 1..2 arguments");
        return method_defined(L, recv.as.klass, argv[0], argc == 1 || rn_truthy(argv[1]),
                              query->visibility, out);
    }
    if (query->kind == REF_UNDEFINED) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        return list_methods(L, recv, query, false, out);
    }
    if (argc > 1) return rn_fail(L, RN_ARGUMENT, "expected 0..1 arguments");
    return list_methods(L, recv, query, !argc || rn_truthy(argv[0]), out);
}
