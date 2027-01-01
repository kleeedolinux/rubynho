#include "api.h"
#include "userdata.h"

/* The maximum slot count bounds the product and alignment adjustment. */
_Static_assert(UINT16_MAX <= (SIZE_MAX - sizeof(Userdata) - _Alignof(max_align_t)) / sizeof(Value),
               "userdata slots must fit size_t");

static size_t slot_bytes(unsigned slots) {
    size_t align = _Alignof(max_align_t);
    return ((size_t)slots * sizeof(Value) + align - 1) / align * align;
}

static void *userdata_payload(Userdata *u) {
    return (unsigned char *)u + sizeof *u + slot_bytes(u->count);
}

void *rn_newuserdata(rn_State *L, size_t size, const rn_UserType *type) {
    return rn_newuserdatauv(L, size, type, 0);
}

void *rn_newuserdatauv(rn_State *L, size_t size, const rn_UserType *type, unsigned slots) {
    if (!rn_api_ready(L)) return NULL;
    if (!type) {
        rn_fail(L, RN_API, "missing userdata type");
        return NULL;
    }
    if (L->top >= RN_STACK_MAX) {
        rn_fail(L, RN_LIMIT, "stack limit exceeded");
        return NULL;
    }
    if (slots > UINT16_MAX) {
        rn_fail(L, RN_API, "too many userdata slots");
        return NULL;
    }
    size_t offset = sizeof(Userdata) + slot_bytes(slots);
    /* Even an empty value has a stable address distinct from NULL. */
    size_t bytes = size ? size : 1;
    if (offset > UINT32_MAX || bytes > UINT32_MAX - offset || bytes > SIZE_MAX - offset) {
        rn_fail(L, RN_MEMORY, "userdata too large");
        return NULL;
    }
    Userdata *u = rn_alloc_obj(L, RN_USERDATA, offset + bytes);
    if (!u) return NULL;
    u->size = (uint32_t)size;
    u->count = (uint16_t)slots;
    for (unsigned i = 0; i < slots; ++i) userdata_values(u)[i] = rn_nil();
    if (!rn_api_push(L, rn_obj(RN_USERDATA, u))) return NULL;
    /* Arm the finalizer only for storage successfully returned to the host. */
    u->type = type;
    return userdata_payload(u);
}

static Userdata *userdata_at(const rn_State *L, int index) {
    const Value *v = rn_api_at(L, index);
    return v && v->type == RN_USERDATA ? (Userdata *)v->as.obj : NULL;
}

unsigned rn_uservaluecount(const rn_State *L, int index) {
    Userdata *u = userdata_at(L, index);
    return u ? u->count : 0;
}

static Value *user_slot(rn_State *L, int index, unsigned slot) {
    if (!rn_api_ready(L)) return NULL;
    Userdata *u = userdata_at(L, index);
    if (!u) {
        rn_fail(L, RN_TYPE, "expected userdata at index %d", index);
        return NULL;
    }
    if (!slot || slot > u->count) {
        rn_fail(L, RN_INDEX, "invalid userdata slot %u", slot);
        return NULL;
    }
    return &userdata_values(u)[slot - 1];
}

bool rn_getiuservalue(rn_State *L, int index, unsigned slot) {
    Value *v = user_slot(L, index, slot);
    return v && rn_api_push(L, *v);
}

bool rn_setiuservalue(rn_State *L, int index, unsigned slot) {
    Value *v = user_slot(L, index, slot);
    if (!v) return false;
    /* Resolving a valid index guarantees at least one visible stack slot. */
    rn_gc_preserve(L, *v);
    *v = L->stack[--L->top];
    return true;
}

void *rn_touserdata(const rn_State *L, int index, const rn_UserType *type) {
    Userdata *u = userdata_at(L, index);
    return u && type && u->type == type ? userdata_payload(u) : NULL;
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
    type->finalize(userdata_payload(u), u->size);
    L->status = status;
    L->finalizing = finalizing;
    L->writing = writing;
    L->base = base;
}

bool rn_checkpayload(rn_State *L, int index, const rn_UserType *type, size_t size, void **out) {
    if (!rn_api_ready(L)) return false;
    if (!out) return rn_fail(L, RN_API, "missing userdata destination");
    void *payload;
    if (!rn_checkuserdata(L, index, type, &payload)) return false;
    if (rn_userdatasize(L, index) != size)
        return rn_fail(L, RN_TYPE, "invalid userdata size at index %d", index);
    *out = payload;
    return true;
}

/* Records contain no Ruby references and own their names. Copy the
 * function before invoking it so it can remove its own registration. */
typedef struct UserMethod {
    struct UserMethod *next;
    const rn_UserType *type;
    rn_CFunction fn;
    uint64_t hash;
    size_t len;
    char name[];
} UserMethod;

enum { USER_BUCKETS = 16 };
struct UserMethods {
    size_t count;
    UserMethod *buckets[USER_BUCKETS];
};

static void drop_method(rn_State *L, UserMethod **slot) {
    UserMethod *m = *slot;
    *slot = m->next;
    rn_resize(L, m, sizeof *m + m->len, 0);
    --L->user_methods->count;
}

void rn_free_usermethods(rn_State *L) {
    struct UserMethods *table = L->user_methods;
    if (!table) return;
    for (size_t i = 0; i < USER_BUCKETS; ++i)
        while (table->buckets[i]) drop_method(L, &table->buckets[i]);
    rn_resize(L, table, sizeof *table, 0);
    L->user_methods = NULL;
}

bool rn_setusermethod(rn_State *L, const rn_UserType *type, const char *name, rn_CFunction fn) {
    if (!rn_api_ready(L)) return false;
    if (!type || !name || !*name) return rn_fail(L, RN_API, "expected userdata type and method name");
    size_t len = strlen(name);
    if (len > UINT32_MAX || len > SIZE_MAX - sizeof(UserMethod))
        return rn_fail(L, RN_MEMORY, "userdata method name too long");
    uint64_t hash = rn_string_hash(name, len);
    size_t bucket = hash % USER_BUCKETS;
    struct UserMethods *table = L->user_methods;
    if (table) {
        for (UserMethod **slot = &table->buckets[bucket]; *slot; slot = &(*slot)->next) {
            UserMethod *m = *slot;
            if (m->type != type || m->hash != hash || m->len != len ||
                memcmp(m->name, name, len)) continue;
            if (fn) m->fn = fn;
            else {
                drop_method(L, slot);
                if (!table->count) rn_free_usermethods(L);
            }
            return true;
        }
    }
    if (!fn) return true;
    if (!table) {
        table = rn_resize(L, NULL, 0, sizeof *table);
        if (!table) return false;
        *table = (struct UserMethods){0};
        L->user_methods = table;
    }
    UserMethod *m = rn_resize(L, NULL, 0, sizeof *m + len);
    if (!m) {
        if (!table->count) rn_free_usermethods(L);
        return false;
    }
    *m = (UserMethod){table->buckets[bucket], type, fn, hash, len};
    memcpy(m->name, name, len);
    table->buckets[bucket] = m;
    ++table->count;
    rn_safepoint(L);
    return true;
}

rn_CFunction rn_usermethod(rn_State *L, Value receiver, const String *name) {
    const Userdata *u = (const Userdata *)receiver.as.obj;
    const UserMethod *m = L->user_methods->buckets[name->hash % USER_BUCKETS];
    unsigned probes = 0;
    for (; m; m = m->next) {
        if (++probes == 8) {
            if (!rn_charge(L, 8)) return NULL;
            probes = 0;
        }
        if (m->type != u->type || name->hash != m->hash || m->len != name->len) continue;
        if (name->len >= 64 && !rn_charge(L, name->len / 64)) return NULL;
        if (!memcmp(m->name, name->data, name->len)) return m->fn;
    }
    return NULL;
}
