#include "api.h"

/* Payload storage follows the header in the same accounted allocation.
 * Keep it untyped so hosts can construct objects with fundamental alignment. */
typedef struct {
    _Alignas(max_align_t) Obj obj;
    const rn_UserType *type;
    size_t size;
} Userdata;

_Static_assert(sizeof(Userdata) % _Alignof(max_align_t) == 0,
               "userdata must preserve malloc alignment");

void *rn_newuserdata(rn_State *L, size_t size, const rn_UserType *type) {
    if (!rn_api_ready(L)) return NULL;
    if (!type) {
        rn_fail(L, RN_API, "missing userdata type");
        return NULL;
    }
    if (L->top >= RN_STACK_MAX) {
        rn_fail(L, RN_LIMIT, "stack limit exceeded");
        return NULL;
    }
    /* Even an empty value has a stable address distinct from NULL. */
    size_t bytes = size ? size : 1;
    if (bytes > UINT32_MAX - sizeof(Userdata) || bytes > SIZE_MAX - sizeof(Userdata)) {
        rn_fail(L, RN_MEMORY, "userdata too large");
        return NULL;
    }
    Userdata *u = rn_alloc_obj(L, RN_USERDATA, sizeof(Userdata) + bytes);
    if (!u) return NULL;
    u->size = size;
    if (!rn_api_push(L, rn_obj(RN_USERDATA, u))) return NULL;
    /* Arm the finalizer only for storage successfully returned to the host. */
    u->type = type;
    return u + 1;
}

static Userdata *userdata_at(const rn_State *L, int index) {
    const Value *v = rn_api_at(L, index);
    return v && v->type == RN_USERDATA ? (Userdata *)v->as.obj : NULL;
}

void *rn_touserdata(const rn_State *L, int index, const rn_UserType *type) {
    Userdata *u = userdata_at(L, index);
    return u && type && u->type == type ? u + 1 : NULL;
}

size_t rn_userdatasize(const rn_State *L, int index) {
    Userdata *u = userdata_at(L, index);
    return u ? u->size : 0;
}

bool rn_checkuserdata(rn_State *L, int index, const rn_UserType *type, void **out) {
    if (!rn_api_ready(L)) return false;
    if (!type || !out) return rn_fail(L, RN_API, "missing userdata type or destination");
    void *value = rn_touserdata(L, index, type);
    if (!value)
        return rn_fail(L, RN_TYPE, "expected %.160s at index %d",
                       type->name ? type->name : "userdata", index);
    *out = value;
    return true;
}

void rn_finalize_userdata(rn_State *L, Obj *obj) {
    Userdata *u = (Userdata *)obj;
    const rn_UserType *type = u->type;
    u->type = NULL;
    if (!type || !type->finalize) return;

    /* Finalizers run inside sweep or teardown. Hide roots and preserve any
     * pending error, even when a callback attempts to enter via a saved L. */
    const bool writing = L->writing, finalizing = L->finalizing;
    const size_t base = L->base;
    const rn_Status status = L->status;
    L->base = L->top;
    L->writing = true;
    L->finalizing = true;
    L->status = RN_API;
    type->finalize(u + 1, u->size);
    L->status = status;
    L->finalizing = finalizing;
    L->writing = writing;
    L->base = base;
}
