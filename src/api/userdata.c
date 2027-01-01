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
    const UserMethod *hot;
    size_t hot_cost;
};

static UserMethod *registered_method(const struct UserMethods *table, const rn_UserType *type,
                                     const char *name, size_t len, uint64_t hash) {
    for (UserMethod *m = table->buckets[hash % USER_BUCKETS]; m; m = m->next)
        if (m->type == type && m->hash == hash && m->len == len && !memcmp(m->name, name, len))
            return m;
    return NULL;
}

static void drop_method(rn_State *L, struct UserMethods *table, UserMethod **slot) {
    UserMethod *m = *slot;
    *slot = m->next;
    rn_resize(L, m, sizeof *m + m->len, 0);
    --table->count;
}

/* Only the prefix before each old bucket head belongs to a pending batch. */
static void release_methods(rn_State *L, struct UserMethods *table, const struct UserMethods *old) {
    for (size_t i = 0; i < USER_BUCKETS; ++i) {
        UserMethod *stop = old ? old->buckets[i] : NULL;
        while (table->buckets[i] != stop) drop_method(L, table, &table->buckets[i]);
    }
}

void rn_free_usermethods(rn_State *L) {
    struct UserMethods *table = L->user_methods;
    if (!table) return;
    release_methods(L, table, NULL);
    rn_resize(L, table, sizeof *table, 0);
    L->user_methods = NULL;
}

bool rn_setusermethod(rn_State *L, const rn_UserType *type, const char *name, rn_CFunction fn) {
    const rn_UserMethod method = {name, fn};
    return rn_setusermethods(L, type, &method, 1);
}

bool rn_setusermethods(rn_State *L, const rn_UserType *type,
                       const rn_UserMethod *methods, size_t count) {
    if (!rn_api_ready(L)) return false;
    if (!type || (count && !methods) || count > SIZE_MAX / sizeof *methods)
        return rn_fail(L, RN_API, "invalid userdata method table");
    if (!count) return true;

    /* Copy just the bucket heads. No callbacks, safe points, or edits to
     * shared records until all new names fit in the state's memory quota. */
    struct UserMethods *table = L->user_methods;
    struct UserMethods batch = {0};
    if (table) batch = *table;
    size_t before = batch.count;
    bool edits = false;
    unsigned removals = 0;
    for (size_t i = 0; i < count; ++i) {
        const char *name = methods[i].name;
        if (!name || !*name) {
            rn_fail(L, RN_API, "expected userdata method name");
            goto rollback;
        }
        size_t len = strlen(name);
        if (len > UINT32_MAX || len > SIZE_MAX - sizeof(UserMethod)) {
            rn_fail(L, RN_MEMORY, "userdata method name too long");
            goto rollback;
        }
        uint64_t hash = rn_string_hash(name, len);
        size_t bucket = hash % USER_BUCKETS;
        if (registered_method(&batch, type, name, len, hash)) {
            edits = true;
            if (!methods[i].fn) removals |= 1u << bucket;
            continue;
        }
        if (!methods[i].fn) continue;
        UserMethod *m = rn_resize(L, NULL, 0, sizeof *m + len);
        if (!m) goto rollback;
        *m = (UserMethod){batch.buckets[bucket], type, methods[i].fn, hash, len};
        memcpy(m->name, name, len);
        batch.buckets[bucket] = m;
        ++batch.count;
    }
    if (!batch.count) return true;
    if (!table) {
        table = rn_resize(L, NULL, 0, sizeof *table);
        if (!table) goto rollback;
        L->user_methods = table;
    }

    /* Existing entries and repeated names require a second pass. Delay
     * unlinking until every replacement has been applied in input order. */
    bool allocated = batch.count > before;
    batch.hot = NULL;
    if (edits) {
        for (size_t i = 0; i < count; ++i) {
            const char *name = methods[i].name;
            size_t len = strlen(name);
            UserMethod *m = registered_method(&batch, type, name, len, rn_string_hash(name, len));
            if (m) m->fn = methods[i].fn;
        }
        for (size_t i = 0; removals; ++i, removals >>= 1) {
            if (!(removals & 1u)) continue;
            UserMethod **slot = &batch.buckets[i];
            while (*slot) {
                if ((*slot)->fn) slot = &(*slot)->next;
                else drop_method(L, &batch, slot);
            }
        }
    }
    *table = batch;
    if (!batch.count) rn_free_usermethods(L);
    else if (allocated) rn_safepoint(L);
    return true;

rollback:
    release_methods(L, &batch, table);
    return false;
}

rn_CFunction rn_usermethod(rn_State *L, Value receiver, const String *name) {
    const Userdata *u = (const Userdata *)receiver.as.obj;
    struct UserMethods *table = L->user_methods;
    const UserMethod *hot = table->hot;
    /* Remember only deep matches with bounded names. Charge the exact
     * original probe cost, even if this send skips the bucket walk. */
    if (hot && hot->type == u->type && hot->hash == name->hash &&
        hot->len == name->len && !memcmp(hot->name, name->data, name->len))
        return rn_charge(L, table->hot_cost) ? hot->fn : NULL;

    size_t probes = 0;
    for (const UserMethod *m = table->buckets[name->hash % USER_BUCKETS]; m; m = m->next) {
        if (++probes % 8 == 0 && !rn_charge(L, 8)) return NULL;
        if (m->type != u->type || name->hash != m->hash || m->len != name->len) continue;
        if (name->len >= 64 && !rn_charge(L, name->len / 64)) return NULL;
        if (!memcmp(m->name, name->data, name->len)) {
            if (probes >= 8 && name->len < 64) {
                table->hot = m;
                table->hot_cost = probes - probes % 8;
            }
            return m->fn;
        }
    }
    return NULL;
}
