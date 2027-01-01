#include "object.h"
#include "../lex/lex.h"

static bool wrong_arity(rn_State *L)
{
    return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
}

static bool derives(rn_State *L, Class *child, Class *base)
{
    for (; child; child = child->super) {
        if (!rn_charge(L, 1)) return false;
        if (child == base || child->origin == base) return true;
    }
    return false;
}

static bool compare_classes(rn_State *L, Class *lhs, String *name, Value rhs, Value *out)
{
    if (rhs.type != RN_CLASS) {
        if (!rn_name_is(name, "<=>")) return rn_fail(L, RN_TYPE, "expected class or module");
        *out = rn_nil();
        return true;
    }
    Class *other = rhs.as.klass;
    int order = 0;
    if (other != lhs) {
        if (derives(L, lhs, other)) order = -1;
        else if (L->status == RN_OK && derives(L, other, lhs)) order = 1;
        else {
            *out = rn_nil();
            return L->status == RN_OK;
        }
    }
    if (rn_name_is(name, "<=>")) *out = rn_int(order);
    else if (name->data[0] == '<') *out = rn_bool(order < 0 || (order == 0 && name->len == 2));
    else *out = rn_bool(order > 0 || (order == 0 && name->len == 2));
    return true;
}

/* Object provides the global namespace. A qualified path must not fall
 * back to this namespace after resolving its first component. */
static bool find_constant(rn_State *L, Class *owner, String *key, bool inherit,
                          bool first, Value *out)
{
    for (Class *c = owner; c; c = c->super) {
        if (c == L->object_class && c != owner && !first) break;
        if (!rn_charge(L, 1)) return false;
        if (obj_const_find_local(L, c, key, out)) return true;
        if (!inherit) return false;
    }
    return first && owner->module && obj_const_find_local(L, L->object_class, key, out);
}

static bool constant_method(rn_State *L, Class *owner, String *name, int argc,
                            const Value *argv, Value *out)
{
    bool set = rn_name_is(name, "const_set");
    bool defined = rn_name_is(name, "const_defined?");
    if (argc < (set ? 2 : 1) || argc > 2) return wrong_arity(L);
    if (!rn_isstr(argv[0])) return rn_fail(L, RN_TYPE, "expected string or symbol");
    bool path = !set && argv[0].type == RN_STRING;
    bool inherit = argc == 1 || rn_truthy(argv[1]);
    String *s = argv[0].as.str;
    if (!rn_charge(L, s->len)) return false;
    size_t pos = 0;
    if (path && s->len >= 2 && memcmp(s->data, "::", 2) == 0) {
        owner = L->object_class;
        pos = 2;
    }
    bool first = true;
    for (;;) {
        if (pos == s->len || s->data[pos] < 'A' || s->data[pos] > 'Z')
            return rn_fail(L, RN_NAME, "invalid constant name");
        Lexer lex;
        lex_init(&lex, s->data + pos, s->len - pos);
        lex.prev = TK_COLON2; /* BEGIN and END are legal constant names here. */
        Token t = lex_next(&lex);
        if (t.kind != TK_CONST || !t.len)
            return rn_fail(L, RN_NAME, "invalid constant name");
        size_t next = pos + t.len;
        if (next != s->len && (!path || s->len - next < 2 || memcmp(s->data + next, "::", 2)))
            return rn_fail(L, RN_NAME, "invalid constant path");
        String *key = t.len == s->len && (!set || argv[0].type == RN_SYMBOL)
                        ? s : rn_string(L, s->data + pos, t.len);
        if (!key) return false;
        if (set) {
            *out = argv[1];
            return rn_set_const(L, owner, key, *out);
        }
        if (!find_constant(L, owner, key, inherit, first, out)) {
            if (L->status != RN_OK) return false;
            if (!defined) return rn_fail(L, RN_NAME, "uninitialized constant %.200s", key->data);
            *out = rn_bool(false);
            return true;
        }
        if (next == s->len) {
            if (defined) *out = rn_bool(true);
            return true;
        }
        if (out->type != RN_CLASS) return rn_fail(L, RN_TYPE, "expected class or module");
        owner = out->as.klass;
        first = false;
        pos = next + 2;
    }
}

static bool list_constants(rn_State *L, Class *owner, bool inherit, Value *out)
{
    Array *names = rn_array(L, 0);
    Hash *seen = rn_hash(L);
    if (!names || !seen) return false;
    for (Class *c = owner; c; c = c->super) {
        if (c == L->object_class && c != owner) break;
        Hash *table = c == L->object_class ? L->constants : c->constants;
        if (!rn_charge(L, 1)) return false;
        if (table) {
            if (!rn_charge(L, table->len)) return false;
            for (size_t i = 0; i < table->len; ++i) {
                Value key = table->entries[i].key;
                if (rn_hash_get(seen, key).type != RN_NIL) continue;
                if (!rn_hash_set(L, seen, key, rn_bool(true)) ||
                    !rn_array_push(L, names, key)) return false;
            }
        }
        if (!inherit) break;
    }
    *out = rn_obj(RN_ARRAY, names);
    return true;
}

/* Copy the method entry itself so that a later redefinition of the old
 * name leaves the alias alone. A false entry masks inherited definitions. */
static bool edit_methods(rn_State *L, Class *klass, bool alias, int argc,
                         const Value *argv, Value *out)
{
    if (alias ? argc != 2 : argc < 1) return wrong_arity(L);
    if (alias && !rn_isstr(argv[0]))
        return rn_fail(L, RN_TYPE, "expected string or symbol");
    if (alias && !rn_charge(L, argv[0].as.str->len)) return false;
    String *key = NULL;
    for (int i = alias ? 1 : 0; i < argc; ++i) {
        if (!rn_isstr(argv[i])) return rn_fail(L, RN_TYPE, "expected string or symbol");
        String *old = argv[i].as.str;
        if (!rn_charge(L, old->len)) return false;
        Value method = rn_nil();
        for (Class *c = klass; c; c = c->super) {
            if (!rn_charge(L, 1)) return false;
            if (!c->methods) continue;
            method = rn_table_get(c->methods, old);
            if (method.type != RN_NIL) break;
        }
        if (!rn_truthy(method)) return rn_fail(L, RN_NAME, "undefined method %.200s", old->data);
        if (!klass->methods && !(klass->methods = rn_hash(L))) return false;
        Value value = alias ? argv[0] : argv[i];
        key = value.as.str;
        if (value.type == RN_STRING) {
            if (!rn_charge(L, key->len)) return false;
            key = rn_string(L, key->data, key->len);
            if (!key) return false;
        }
        if (!rn_table_set(L, klass->methods, key, alias ? method : rn_bool(false))) return false;
    }
    *out = alias ? rn_obj(RN_SYMBOL, key) : rn_obj(RN_CLASS, klass);
    return true;
}

bool obj_class_method(RN_METHOD_ARGS)
{
    (void)block;
    if (recv.type != RN_CLASS) return false;
    Class *klass = recv.as.klass;
    if (rn_name_is(name, "name") || rn_name_is(name, "inspect") || rn_name_is(name, "to_s")) {
        if (argc) return wrong_arity(L);
        if (rn_name_is(name, "name")) *out = rn_obj(RN_STRING, klass->name);
        else *out = rn_obj(RN_STRING, rn_format(L, recv, rn_name_is(name, "inspect")));
        return out->type == RN_STRING;
    } else if (!klass->module && rn_name_is(name, "superclass")) {
        if (argc) return wrong_arity(L);
        Class *parent = klass->super;
        while (parent && parent->origin) {
            if (!rn_charge(L, 1)) return false;
            parent = parent->super;
        }
        *out = rn_obj(RN_CLASS, parent);
    } else if (rn_name_is(name, "ancestors")) {
        if (argc) return wrong_arity(L);
        Array *a = rn_array(L, 0);
        if (!a) return false;
        for (Class *c = klass; c; c = c->super) {
            if (!rn_charge(L, 1) ||
                !rn_array_push(L, a, rn_obj(RN_CLASS, c->origin ? c->origin : c))) return false;
        }
        *out = rn_obj(RN_ARRAY, a);
    } else if (rn_name_is(name, "===")) {
        if (argc != 1) return wrong_arity(L);
        *out = rn_bool(obj_is_a(L, argv[0], klass));
        return L->status == RN_OK;
    } else if (rn_name_is(name, "<=>") || rn_name_is(name, "<") ||
               rn_name_is(name, ">") || rn_name_is(name, ">=") || rn_name_is(name, "<=")) {
        if (argc != 1) return wrong_arity(L);
        return compare_classes(L, klass, name, argv[0], out);
    } else if (rn_name_is(name, "constants")) {
        if (argc > 1) return wrong_arity(L);
        return list_constants(L, klass, !argc || rn_truthy(argv[0]), out);
    } else if (rn_name_is(name, "const_defined?") || rn_name_is(name, "const_get") ||
               rn_name_is(name, "const_set")) {
        return constant_method(L, klass, name, argc, argv, out);
    } else if (rn_name_is(name, "alias_method") || rn_name_is(name, "undef_method")) {
        return edit_methods(L, klass, rn_name_is(name, "alias_method"), argc, argv, out);
    } else {
        return false;
    }
    return true;
}
