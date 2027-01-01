#include "api.h"
#include "collections/local.h"

rn_Ref rn_ref(rn_State *L, int index) {
    if (!rn_api_ready(L)) return RN_NOREF;
    const Value *value = rn_api_at(L, index);
    if (!value) {
        rn_fail(L, RN_API, "invalid stack index");
        return RN_NOREF;
    }
    /* Never recycle a released handle within this state. */
    if (L->next_ref == INT64_MAX) {
        rn_fail(L, RN_LIMIT, "reference limit exceeded");
        return RN_NOREF;
    }
    if (!L->registry) {
        L->registry = rn_hash(L);
        if (!L->registry) return RN_NOREF;
    }
    rn_Ref ref = L->next_ref + 1;
    if (!rn_hash_set(L, L->registry, rn_int(ref), *value)) return RN_NOREF;
    L->next_ref = ref;
    rn_safepoint(L);
    return ref;
}

bool rn_getref(rn_State *L, rn_Ref ref) {
    if (!rn_api_ready(L)) return false;
    Value value;
    if (ref <= 0 || !L->registry || !rn_hash_find(L->registry, rn_int(ref), &value))
        return rn_fail(L, RN_API, "invalid reference");
    return rn_api_push(L, value);
}

/* The registry is a private integer-keyed Hash. Unlike a Ruby Hash its
 * insertion order is invisible, so a removal can move the last entry.
 * Find each dense entry's one-based slot before changing either index. */
static size_t ref_slot(const Hash *h, size_t index) {
    size_t mask = h->cap * 2 - 1;
    size_t pos = (size_t)h->entries[index].hash & mask;
    for (size_t i = 0; i < h->len && h->slots[pos]; ++i) {
        if (h->slots[pos] == index + 1) return pos;
        pos = (pos + 1) & mask;
    }
    return SIZE_MAX;
}

/* Close a hole in a linear-probing cluster. A slot moves only if probing
 * from its home would otherwise hit the gap. Distances wrap modulo the
 * table size, and every move shortens a probe. At most half the slots
 * are occupied, so an empty one always terminates the cluster. */
static void ref_close_gap(Hash *h, size_t gap) {
    size_t mask = h->cap * 2 - 1;
    for (size_t pos = (gap + 1) & mask; h->slots[pos]; pos = (pos + 1) & mask) {
        size_t home = (size_t)h->entries[h->slots[pos] - 1].hash & mask;
        if (((gap - home) & mask) < ((pos - home) & mask)) {
            h->slots[gap] = h->slots[pos];
            gap = pos;
        }
    }
    h->slots[gap] = 0;
}

bool rn_unref(rn_State *L, rn_Ref ref) {
    /* Like rn_pop, cleanup is available while an error is pending. */
    if (!L) return false;
    if (L->writing) return rn_fail(L, RN_API, "writer cannot reenter its state");
    Hash *h = L->registry;
    size_t i = h && ref > 0 ? col_find(h, rn_int(ref)) : SIZE_MAX;
    if (i == SIZE_MAX) return rn_fail(L, RN_API, "invalid reference");

    size_t last = h->len - 1, gap = 0;
    if (h->slots) {
        gap = ref_slot(h, i);
        size_t moved = i == last ? gap : ref_slot(h, last);
        if (gap == SIZE_MAX || moved == SIZE_MAX)
            return rn_fail(L, RN_API, "invalid reference index");
        h->slots[moved] = (uint32_t)(i + 1);
    }
    /* A caller can retain the removed value on its own stack. The last
     * value may cross a partially scanned cursor. Preserve both old edges
     * without tracing every other reference synchronously. */
    rn_gc_preserve(L, h->entries[i].value);
    if (i != last) {
        rn_gc_preserve(L, h->entries[last].value);
        h->entries[i] = h->entries[last];
    }
    h->len = last;
    if (h->slots) ref_close_gap(h, gap);
    return true;
}
