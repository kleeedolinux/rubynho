#include "internal.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>

static String *field_name(rn_State *L, unsigned index)
{
    char name[] = {'@', (char)('a' + index)};
    Value key = rn_symbol(L, name, sizeof name);
    assert(key.type == RN_SYMBOL);
    return key.as.str;
}

static Value object(rn_State *L)
{
    Instance *instance = rn_alloc_obj(L, RN_OBJECT, sizeof *instance);
    assert(instance);
    instance->klass = L->object_class;
    Value v = rn_obj(RN_OBJECT, instance);
    assert(rn_push(L, v));
    return v;
}

static void check(rn_State *L, Value obj, unsigned n)
{
    Fields *f = obj.as.instance->ivars;
    assert(f && f->len == n);
    for (unsigned i = 0; i < n; ++i) {
        String *key = rn_field_name(f, i);
        assert(key->frozen && key->len == 2 && key->data[1] == (char)('a' + i));
        Value result;
        assert(rn_get_ivar(L, obj, key, &result));
        assert(result.type == RN_ARRAY && result.as.array->len == 1);
        Value item = result.as.array->items[0];
        assert(item.type == RN_INTEGER && item.as.i == (int)i);
    }
}

static Value child(rn_State *L, int i)
{
    Array *array = rn_array(L, 1);
    assert(array && rn_array_push(L, array, rn_int(i)));
    return rn_obj(RN_ARRAY, array);
}

static void finish(rn_State *L)
{
    for (size_t i = 0; i < 4096; ++i)
        if (rn_gcstep(L, 1)) return;
    assert(0 && "collector stalled");
}

static void promote_during_mark(void)
{
    rn_State *L = rn_open();
    assert(L);
    size_t idle = rn_stats(L).memory_used;
    Value v = object(L);
    for (unsigned i = 0; i < 8; ++i) {
        assert(rn_set_ivar(L, v, field_name(L, i), child(L, (int)i)));
        rn_gc(L);
        check(L, v, i + 1);
    }
    Fields *f = v.as.instance->ivars;
    assert(!f->large && f->cap == 8);
    Array *old = f->entries[0].value.as.array;
    assert(!rn_gcstep(L, 1) && !old->obj.marked);
    assert(rn_set_ivar(L, v, field_name(L, 0), child(L, 0)));
    assert(old->obj.marked);
    assert(!f->entries[7].value.as.obj->marked);
    assert(rn_set_ivar(L, v, field_name(L, 8), child(L, 8)));
    f = v.as.instance->ivars;
    assert(f->large && !f->cap && v.as.instance->shape);
    assert(rn_field_value(f, 7)->as.obj->marked);
    finish(L);
    check(L, v, 9);
    rn_gc(L);
    check(L, v, 9);
    assert(rn_set_ivar(L, v, field_name(L, 9), v));
    assert(rn_pop(L, 1));
    rn_gc(L);
    rn_shapes_free(L);
    assert(rn_stats(L).memory_used == idle);
    rn_close(L);
}

static void failed_appends(void)
{
    rn_Config cfg = rn_default_config();
    cfg.memory_limit = 128 * 1024; /* keep optional shape storage disabled */
    rn_State *L = rn_newstate(&cfg);
    assert(L);
    Value v = object(L);
    for (unsigned i = 0; i <= 8; ++i) {
        Fields *before = v.as.instance->ivars;
        String *name = field_name(L, i);
        Value item = child(L, (int)i);
        if (i == 0 || i == 1 || i == 2 || i == 4 || i == 8) {
            L->config.memory_limit = rn_stats(L).memory_used + (i == 8 ? 500 : 0);
            assert(!rn_set_ivar(L, v, name, item) && rn_status(L) == RN_MEMORY);
            assert(v.as.instance->ivars == before);
            L->config.memory_limit = cfg.memory_limit;
            rn_clearerror(L);
            assert(!rn_ivar_defined(v, name));
            if (i) check(L, v, i);
        }
        if (i == 8) {
            L->remaining = 7;
            assert(!rn_set_ivar(L, v, name, item) && rn_status(L) == RN_LIMIT);
            assert(v.as.instance->ivars == before);
            rn_clearerror(L);
            check(L, v, i);
            L->remaining = 8;
        }
        assert(rn_set_ivar(L, v, name, item));
        if (i == 8) assert(!L->remaining);
        rn_gc(L);
        check(L, v, i + 1);
    }
    rn_close(L);
}

static void reflection(void)
{
    rn_State *L = rn_open();
    assert(L);
    const char *program =
        "class Box; def assigned; defined?(@a); end; end; "
        "$box=Box.new; name='@a'; $box.instance_variable_set(name,nil); "
        "name[1]='z'; Box.instance_variable_set(:@a,$box); "
        "$box.assigned && $box.instance_variables == [:@a] && "
        "Box.instance_variable_get(:@a).equal?($box)";
    assert(rn_eval(L, program) == RN_OK && rn_toboolean(L, -1));
    rn_gc(L);
    assert(rn_eval(L, "$box.instance_variable_set('@'+'b'*70,42); "
                      "$box.instance_variable_defined?(:@a) && "
                      "$box.instance_variable_get('@'+'b'*70)==42") == RN_OK);
    assert(rn_toboolean(L, -1));
    rn_gc(L);
    assert(rn_eval(L, "e=RuntimeError.new('old'); e.instance_variable_set(:@x, 42); "
                      "copy=e.exception('new'); e.message=='old' && copy.message=='new' && "
                      "copy.instance_variable_get(:@x)==42") == RN_OK);
    assert(rn_toboolean(L, -1));
    rn_close(L);
}

int main(void)
{
    promote_during_mark();
    failed_appends();
    reflection();
    return 0;
}
