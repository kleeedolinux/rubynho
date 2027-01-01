#include "object.h"
#include "shapes.h"
#include "../lex/lex.h"

static Hash **ivar_slot(Value recv)
{
    if (recv.type == RN_OBJECT) return &recv.as.instance->ivars;
    if (recv.type == RN_CLASS) return &recv.as.klass->ivars;
    return NULL;
}

static bool ivars_lookup(Hash **slot, String *name, Value *out)
{
    return slot && *slot && rn_hash_find(*slot, rn_obj(RN_SYMBOL, name), out);
}

bool rn_get_ivar(rn_State *L, Value recv, String *name, Value *out)
{
    if (name->len >= 64 && !rn_charge(L, name->len / 64)) return false;
    Value *existing = rn_shape_slot(L, recv, name);
    if (existing) *out = *existing;
    else if (!ivars_lookup(ivar_slot(recv), name, out)) *out = rn_nil();
    return true;
}

bool rn_set_ivar(rn_State *L, Value recv, String *name, Value value)
{
    if (name->len >= 64 && !rn_charge(L, name->len / 64)) return false;
    Hash **slot = ivar_slot(recv);
    if (!slot) return rn_fail(L, RN_TYPE, "cannot set instance variables on this receiver");
    Value *existing = rn_shape_slot(L, recv, name);
    if (existing) {
        rn_gc_preserve(L, *existing);
        *existing = value;
        return true;
    }
    if (!*slot) {
        *slot = rn_hash(L);
        if (!*slot) return false;
    }
    size_t before = (*slot)->len;
    if (!rn_hash_set(L, *slot, rn_obj(RN_SYMBOL, name), value)) return false;
    if (recv.type == RN_OBJECT && (*slot)->len != before)
        rn_shape_append(L, recv.as.instance);
    return true;
}

/* Reflection must accept exactly the same identifiers as source code. */
static bool check_name(rn_State *L, Value arg)
{
    if (!rn_isstr(arg))
        return rn_fail(L, RN_TYPE, "expected a symbol or string");
    const String *s = arg.as.str;
    if (!rn_charge(L, s->len)) return false;
    if (s->len > 1 && s->data[0] == '@') {
        Lexer lex;
        lex_init(&lex, s->data, s->len);
        Token t = lex_next(&lex);
        if (t.kind == TK_IVAR && t.len == s->len) return true;
    }
    return rn_fail(L, RN_NAME, "invalid instance variable name");
}

bool obj_ivar_method(RN_METHOD_ARGS)
{
    (void)block;
    if (rn_name_is(name, "instance_variables")) {
        if (argc != 0) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        Hash **slot = ivar_slot(recv);
        Hash *h = slot ? *slot : NULL;
        size_t count = h ? h->len : 0;
        if (count && !rn_charge(L, count)) return false;
        Array *names = rn_array(L, count);
        if (!names) return false;
        for (size_t i = 0; i < count; ++i) {
            if (!rn_array_push(L, names, h->entries[i].key)) return false;
        }
        *out = rn_obj(RN_ARRAY, names);
        return true;
    }

    bool set = rn_name_is(name, "instance_variable_set");
    bool defined = rn_name_is(name, "instance_variable_defined?");
    if (!set && !defined && !rn_name_is(name, "instance_variable_get")) return false;
    if (argc != (set ? 2 : 1))
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
    if (!check_name(L, argv[0])) return false;
    String *ivar = argv[0].as.str;
    if (set) {
        /* rn_hash_set snapshots a mutable key on first insertion. */
        if (!rn_set_ivar(L, recv, ivar, argv[1])) return false;
        *out = argv[1];
    } else if (defined) {
        Value ignored;
        *out = rn_bool(rn_shape_slot(L, recv, ivar) ||
                       ivars_lookup(ivar_slot(recv), ivar, &ignored));
    } else {
        return rn_get_ivar(L, recv, ivar, out);
    }
    return true;
}
