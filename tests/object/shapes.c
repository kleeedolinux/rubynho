#include "internal.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>

static Value blank(rn_State *L)
{
    Instance *instance = rn_alloc_obj(L, RN_OBJECT, sizeof(Instance));
    assert(instance);
    instance->klass = L->object_class;
    return rn_obj(RN_OBJECT, instance);
}

static String *key(rn_State *L, const char *text)
{
    Value v = rn_symbol(L, text, strlen(text));
    assert(v.type == RN_SYMBOL);
    return v.as.str;
}

static void expect(rn_State *L, Value instance, String *name, int n)
{
    Value out;
    assert(rn_get_ivar(L, instance, name, &out));
    assert(out.type == RN_INTEGER && out.as.i == n);
}

static void layouts(void)
{
    rn_State *L = rn_open();
    assert(L && !L->shapes);
    assert(rn_eval(L, "class Pair; attr_accessor :x, :y; "
                      "def initialize(x); @x = x; @y = nil; end; "
                      "def bump; @x += 1; end; end; "
                      "[Pair.new(10), Pair.new(20)]") == RN_OK);
    rn_gc(L);
    Array *pair = L->stack[L->top - 1].as.array;
    Value a = pair->items[0], b = pair->items[1];
    assert(a.as.instance->shape && a.as.instance->shape == b.as.instance->shape);
    assert(rn_stats(L).shape_count == 2);
    String *x = key(L, "@x"), *y = key(L, "@y");
    Value other = blank(L);
    assert(rn_set_ivar(L, other, y, rn_nil()) && rn_set_ivar(L, other, x, rn_int(30)));
    assert(other.as.instance->shape && other.as.instance->shape != a.as.instance->shape);
    assert(!rn_shape_slot(L, a, key(L, "@z")));
    assert(!rn_shape_slot(L, rn_obj(RN_CLASS, a.as.instance->klass), x));
    Value *nil_slot = rn_shape_slot(L, a, y);
    assert(nil_slot && nil_slot->type == RN_NIL);
    size_t used = rn_stats(L).memory_used;
    uint64_t hits = rn_stats(L).shape_hits;
    for (int i = 0; i < 100; ++i) {
        assert(rn_set_ivar(L, a, x, rn_int(i)));
        expect(L, a, x, i);
    }
    assert(rn_stats(L).shape_hits == hits + 200 && rn_stats(L).memory_used == used);
    expect(L, b, x, 20);
    expect(L, other, x, 30);
    rn_gc(L);
    assert(rn_geti(L, 1, 0));
    hits = rn_stats(L).shape_hits;
    assert(rn_callmethod(L, "bump", 0) == RN_OK && rn_tointeger(L, -1) == 100);
    assert(rn_stats(L).shape_hits >= hits + 2);
    assert(rn_eval(L, "p = Pair.new(42); p.instance_variable_defined?(:@y) && "
                      "p.instance_variables == [:@x, :@y] && p.x == 42") == RN_OK);
    assert(rn_toboolean(L, -1));
    rn_close(L);
}

static void collisions_and_eviction(void)
{
    rn_State *L = rn_open();
    assert(L);
    Value obj = blank(L);
    String *x = key(L, "@x"), *y = key(L, "@y"), *z = key(L, "@z");
    /* Force the same fingerprint. Key bytes must still disambiguate. */
    y->hash = z->hash = x->hash;
    assert(rn_set_ivar(L, obj, x, rn_int(1)));
    assert(!rn_shape_slot(L, obj, y));
    assert(rn_set_ivar(L, obj, y, rn_int(2)));
    z->ivar_hint = 2;
    assert(!rn_shape_slot(L, obj, z));
    y->ivar_hint = 1;
    assert(rn_set_ivar(L, obj, y, rn_int(3)));
    assert(y->ivar_hint == 2);
    expect(L, obj, x, 1);
    expect(L, obj, y, 3);
    assert(obj.as.instance->ivars->len == 2);
    size_t used = rn_stats(L).memory_used;
    size_t limit = L->config.memory_limit;
    L->config.memory_limit = used + 16;
    void *memory = rn_resize(L, NULL, 0, 17);
    assert(memory && rn_status(L) == RN_OK);
    rn_resize(L, memory, 17, 0);
    assert(!L->shapes && rn_stats(L).memory_used < used);
    L->config.memory_limit = limit;
    Value fresh = blank(L);
    assert(rn_set_ivar(L, fresh, x, rn_int(4)) && rn_set_ivar(L, fresh, y, rn_int(5)));
    assert(!rn_shape_slot(L, obj, x) && rn_shape_slot(L, fresh, x));
    expect(L, obj, y, 3);
    rn_close(L);
}

static void guarded_hints(void)
{
    rn_State *L = rn_open();
    assert(L);
    Value left = blank(L), right = blank(L);
    String *x = key(L, "@x"), *y = key(L, "@y");
    assert(rn_set_ivar(L, left, x, rn_int(1)) && rn_set_ivar(L, left, y, rn_int(2)));
    assert(rn_set_ivar(L, right, y, rn_int(3)) && rn_set_ivar(L, right, x, rn_int(4)));
    /* Reuse one mutable query name with two receiver layouts. No index
     * may be trusted after either the name or the receiver has changed. */
    String *name = rn_string(L, "@x", 2);
    assert(name && !name->ivar_hint);
    expect(L, left, name, 1);
    assert(name->ivar_hint == 1);
    expect(L, right, name, 4);
    assert(name->ivar_hint == 2);
    name->data[1] = 'y';
    rn_string_seal(name);
    assert(rn_set_ivar(L, right, name, rn_int(5)));
    assert(name->ivar_hint == 1);
    expect(L, right, x, 4);
    expect(L, right, y, 5);
    name->ivar_hint = UINT8_MAX;
    expect(L, left, name, 2);
    assert(name->ivar_hint == 2);

    /* A single bytecode access site must handle alternating layouts. */
    assert(rn_eval(L, "class Swapped; def initialize(reverse); "
                      "if reverse; @y = 4; @x = 10; else; @x = 20; @y = 7; end; end; "
                      "def move; @x += @y; end; end; "
                      "a = Swapped.new(true); b = Swapped.new(false); "
                      "[a.move, b.move, a.move, b.move] == [14, 27, 18, 34]") == RN_OK);
    assert(rn_toboolean(L, -1));
    rn_close(L);
}

static void fallback(void)
{
    rn_State *L = rn_open();
    assert(L);
    Value obj = blank(L);
    String *x = key(L, "@x");
    size_t limit = L->config.memory_limit;
    /* Exactly enough for the first compact field, no room for optional caching. */
    L->config.memory_limit = rn_stats(L).memory_used + sizeof(Fields) + sizeof(Field);
    assert(rn_set_ivar(L, obj, x, rn_int(7)) && rn_status(L) == RN_OK);
    assert(!L->shapes && rn_stats(L).memory_used == L->config.memory_limit);
    expect(L, obj, x, 7);
    L->config.memory_limit = limit;
    Value large = blank(L);
    for (int i = 0; i < 192; ++i) {
        char text[16];
        snprintf(text, sizeof(text), "@field%d", i);
        String *name = key(L, text);
        Value item = blank(L);
        assert(rn_set_ivar(L, item, name, rn_int(i)));
        assert(rn_set_ivar(L, item, name, rn_int(i + 1)));
        expect(L, item, name, i + 1);
        if (i < 24) {
            assert(rn_set_ivar(L, large, name, rn_int(i)));
            if (i < 16) assert(rn_shape_slot(L, large, name));
        }
    }
    assert(rn_stats(L).shape_count <= 127);
    assert(!large.as.instance->shape);
    expect(L, large, key(L, "@field0"), 0);
    expect(L, large, key(L, "@field23"), 23);
    String *long_name = key(L, "@abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijkl");
    L->remaining = 0;
    assert(!rn_set_ivar(L, large, long_name, rn_int(6)) && rn_status(L) == RN_LIMIT);
    assert(large.as.instance->ivars->len == 24);
    rn_close(L);
}

int main(void)
{
    layouts();
    collisions_and_eviction();
    guarded_hints();
    fallback();
    return 0;
}
