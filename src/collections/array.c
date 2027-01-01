#include "local.h"
#include "runtime/spares.h"

#define ARRAY_LIMIT (SIZE_MAX / sizeof(Value))
_Static_assert(ARRAY_LIMIT <= INT64_MAX, "array lengths must fit signed indices");

bool col_reserve(rn_State *L, Array *a, size_t count)
{
    if (count <= a->cap) return true;
    if (count > ARRAY_LIMIT) return rn_fail(L, RN_RANGE, "array too large");

    size_t cap = a->cap;
    if (cap <= ARRAY_LIMIT / 2) cap *= 2;
    else cap = ARRAY_LIMIT;
    if (cap < count) cap = count;

    bool embedded = rn_array_embedded(a);
    Value *items = rn_resize(L, embedded ? NULL : a->items,
                             embedded ? 0 : a->cap * sizeof(Value), cap * sizeof(Value));
    if (!items) return false;
    if (embedded && a->len) memcpy(items, a->initial, a->len * sizeof(Value));
    a->items = items;
    a->cap = cap;
    return true;
}

Array *rn_array(rn_State *L, size_t capacity)
{
    /* Co-allocate small literal and tuple data with the non-moving object.
     * A growing array spills once and the collector keeps tracing items. */
    size_t initial = capacity <= RN_ARRAY_INLINE ? capacity : 0;
    Array *a = rn_alloc_obj(L, RN_ARRAY, sizeof(Array) + initial * sizeof(Value));
    if (!a) return NULL;
    if (initial) {
        a->items = a->initial;
        a->cap = initial;
    } else if (capacity && !col_reserve(L, a, capacity)) return NULL;
    return a;
}

/* Literals and slices fully initialize every slot. On a cache hit, replace
 * old values in one pass before linking the fresh array into the heap. */
Array *rn_array_copy(rn_State *L, const Value *values, size_t count)
{
    if (count <= RN_ARRAY_INLINE) {
        Obj *cell = L->spare_arrays[count];
        size_t bytes = count * sizeof(Value);
        if (cell && cell->size == sizeof(Array) + bytes) {
            take_spare(L, &L->spare_arrays[count]);
            Array *a = (Array *)cell;
            a->len = a->cap = count;
            a->items = count ? a->initial : NULL;
            if (count) memcpy(a->items, values, bytes);
            link_cell(L, cell, RN_ARRAY, sizeof(Array) + bytes);
            return a;
        }
    }
    Array *a = rn_array(L, count);
    if (!a) return NULL;
    if (count) memcpy(a->items, values, count * sizeof(Value));
    a->len = count;
    return a;
}

bool rn_array_push(rn_State *L, Array *a, Value v)
{
    if (!a) return rn_fail(L, RN_API, "missing array");
    if (a->len == a->cap && !col_reserve(L, a, a->len ? a->len + 1 : 4)) return false;
    a->items[a->len++] = v;
    return true;
}

Value rn_array_get(const Array *a, int64_t index)
{
    if (!a) return rn_nil();
    if (index < 0) index += (int64_t)a->len;
    if (index < 0 || (uint64_t)index >= a->len) return rn_nil();
    return a->items[(size_t)index];
}

bool rn_array_set(rn_State *L, Array *a, int64_t index, Value v)
{
    if (!a) return rn_fail(L, RN_API, "missing array");
    if (index < 0) index += (int64_t)a->len;
    if (index < 0) return rn_fail(L, RN_RANGE, "array index too small");
    if ((uint64_t)index >= ARRAY_LIMIT) return rn_fail(L, RN_RANGE, "array index too large");

    size_t i = (size_t)index;
    if (i >= a->len) {
        /* Budget the implicit nils before growing or changing the array. */
        if (i > a->len && !rn_charge(L, i - a->len)) return false;
        if (!col_reserve(L, a, i + 1)) return false;
        while (a->len < i) a->items[a->len++] = rn_nil();
        a->len = i + 1;
    } else rn_gc_preserve(L, a->items[i]);
    a->items[i] = v;
    return true;
}
