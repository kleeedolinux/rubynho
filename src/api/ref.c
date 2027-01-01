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

bool rn_unref(rn_State *L, rn_Ref ref) {
    /* Like rn_pop, cleanup is available while an error is pending. */
    if (!L) return false;
    if (L->writing) return rn_fail(L, RN_API, "writer cannot reenter its state");
    Hash *h = L->registry;
    if (!h || ref <= 0 || !col_remove(L, h, col_find(h, rn_int(ref))))
        return rn_fail(L, RN_API, "invalid reference");
    return true;
}
