#include "internal.h"
#include "object/shapes.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

static String *colliding_name(rn_State *L, unsigned index)
{
    const char name[] = {'@', (char)('a' + index)};
    Value key = rn_symbol(L, name, sizeof name);
    assert(key.type == RN_SYMBOL);
    key.as.str->hash = SHAPE_FIELDS - 1;
    return key.as.str;
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    Instance *instance = rn_alloc_obj(L, RN_OBJECT, sizeof *instance);
    assert(instance);
    instance->klass = L->object_class;
    Value obj = rn_obj(RN_OBJECT, instance);
    assert(rn_push(L, obj));

    /* Start in bucket 15, wrap around, then fill every remaining bucket.
     * The first occupied bucket stores index zero, the last index 15. */
    for (unsigned i = 0; i < SHAPE_FIELDS; ++i) {
        assert(rn_set_ivar(L, obj, colliding_name(L, i), rn_int(i)));
        assert(instance->shape && instance->ivars->len == i + 1);
    }
    /* Two layouts with equal low 32 bits can share the slot map even
     * when their full hashes and field names differ. */
    Instance *other = rn_alloc_obj(L, RN_OBJECT, sizeof *other);
    assert(other);
    other->klass = L->object_class;
    Value reversed = rn_obj(RN_OBJECT, other);
    assert(rn_push(L, reversed));
    for (unsigned i = 0; i < SHAPE_FIELDS; ++i) {
        String *key = colliding_name(L, SHAPE_FIELDS - i - 1);
        key->hash |= UINT64_C(1) << 40;
        assert(rn_set_ivar(L, reversed, key, rn_int(i)));
    }
    assert(instance->shape == other->shape);
    rn_gc(L);
    for (unsigned i = 0; i < SHAPE_FIELDS; ++i) {
        String *name = colliding_name(L, i);
        name->ivar_hint = (uint8_t)((i + 1) % SHAPE_FIELDS + 1);
        Value *slot = rn_shape_slot(L, obj, name);
        assert(slot && slot->type == RN_INTEGER && slot->as.i == i);
        assert(name->ivar_hint == i + 1);
        assert(rn_set_ivar(L, obj, name, rn_int(i + 20)));
        String *query = colliding_name(L, i);
        query->hash |= UINT64_C(1) << 40;
        query->ivar_hint = name->ivar_hint;
        slot = rn_shape_slot(L, reversed, query);
        assert(slot && slot->type == RN_INTEGER && slot->as.i == SHAPE_FIELDS - i - 1);
    }

    String *extra = colliding_name(L, SHAPE_FIELDS);
    extra->ivar_hint = 1;
    assert(!rn_shape_slot(L, obj, extra));
    assert(rn_set_ivar(L, obj, extra, rn_int(SHAPE_FIELDS + 20)));
    assert(!instance->shape);
    rn_gc(L);
    for (unsigned i = 0; i <= SHAPE_FIELDS; ++i) {
        Value found;
        assert(rn_get_ivar(L, obj, colliding_name(L, i), &found));
        assert(found.type == RN_INTEGER && found.as.i == i + 20);
    }
    rn_close(L);
    return 0;
}
