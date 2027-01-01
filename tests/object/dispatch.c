#include "object/object.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

static String *identifier(rn_State *L, const char *s)
{
    String *name = rn_string(L, s, strlen(s));
    assert(name);
    return name;
}

/* Exercise dispatch independently of source parsing. */
static Function *predicate(rn_State *L, bool answer)
{
    Function *fn = rn_alloc_obj(L, RN_FUNCTION, sizeof(*fn));
    assert(fn);
    fn->name = identifier(L, "ready?");
    fn->code = rn_resize(L, NULL, 0, 2 * sizeof(Insn));
    assert(fn->code);
    fn->count = fn->capacity = 2;
    fn->code[0] = (Insn){.op = answer ? OP_TRUE : OP_FALSE};
    fn->code[1] = (Insn){.op = OP_RETURN};
    return fn;
}

static Value call(rn_State *L, Value recv, const char *name)
{
    Value result;
    assert(rn_send(L, recv, identifier(L, name), 0, NULL, rn_nil(), &result));
    return result;
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L && rn_class_of(L, L->main) == L->object_class);
    assert(rn_name_is(rn_class_of(L, rn_bool(false))->name, "FalseClass"));
    assert(rn_class_of(L, rn_bool(true)) != rn_class_of(L, rn_bool(false)));

    Function body = {.name = identifier(L, "Parent")};
    Class *parent, *child;
    assert(rn_open_class(L, NULL, rn_nil(), &body, false, &parent));
    Value base = rn_obj(RN_CLASS, parent);
    body.name = identifier(L, "Child");
    assert(rn_open_class(L, NULL, base, &body, false, &child));
    assert(child->super == parent);
    Value out;
    assert(rn_set_const(L, parent, identifier(L, "Code"), rn_int(42)));
    assert(rn_get_const(L, child, identifier(L, "Code"), &out));
    assert(out.type == RN_INTEGER && out.as.i == 42);
    assert(rn_set_const(L, child, identifier(L, "Code"), rn_nil()));
    assert(rn_get_const(L, child, identifier(L, "Code"), &out) && out.type == RN_NIL);

    assert(rn_define(L, parent, base, predicate(L, true), false));
    Value derived = rn_obj(RN_CLASS, child);
    Value first = call(L, derived, "new");
    assert(rn_push(L, first) && rn_class_of(L, first) == child);
    Value second = call(L, derived, "new");
    assert(rn_push(L, second));
    Class *owner;
    assert(obj_lookup(L, first, identifier(L, "ready?"), &owner, &out));
    assert(owner == parent && out.type == RN_FUNCTION);
    assert(rn_truthy(call(L, first, "ready?")));
    assert(rn_define(L, child, first, predicate(L, false), true));
    assert(rn_set_ivar(L, first, identifier(L, "@link"), first));
    assert(rn_set_ivar(L, first, identifier(L, "@text"), rn_str(L, "ok", 2)));

    rn_gc(L);
    assert(rn_get_ivar(L, first, identifier(L, "@text"), &out));
    assert(out.type == RN_STRING && rn_name_is(out.as.str, "ok"));
    assert(rn_get_ivar(L, second, identifier(L, "@text"), &out) && out.type == RN_NIL);
    out = call(L, first, "ready?");
    assert(out.type == RN_BOOL && !out.as.boolean);
    assert(rn_truthy(call(L, second, "ready?")));

    rn_gc(L);
    size_t live = rn_stats(L).memory_used;
    assert(rn_pop(L, 2));
    rn_gc(L);
    assert(rn_stats(L).memory_used < live);
    assert(rn_get_const(L, NULL, identifier(L, "Child"), &out));
    assert(out.type == RN_CLASS && out.as.klass == child);
    rn_close(L);
    return 0;
}
