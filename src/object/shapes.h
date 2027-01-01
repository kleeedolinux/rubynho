#ifndef RN_OBJECT_SHAPES_H
#define RN_OBJECT_SHAPES_H

#include "internal.h"

/* Zero denotes the empty shape or an untracked layout. A transition is
 * keyed by (parent, field hash). The slot map indexes the instance's own
 * insertion-ordered entries. It never retains addresses into the heap. */
enum {
    SHAPE_FIELDS = 16,
    SHAPE_LIMIT = 127,
    SHAPE_BUCKETS = 256,
    SHAPE_PROBES = 16
};

typedef struct {
    /* One four-bit entry index per bucket. A separate bit mask keeps
     * index zero distinct from an empty bucket, even at full capacity. */
    uint64_t slots;
    uint32_t hash; /* Layout fingerprint only. Lookups verify the key. */
    uint16_t occupied;
    uint8_t parent, depth;
} FieldShape;
_Static_assert(SHAPE_FIELDS == 16, "packed field indices are four bits");

struct ShapeTable {
    FieldShape nodes[SHAPE_LIMIT + 1];
    uint8_t transitions[SHAPE_BUCKETS];
    uint32_t base;
    uint8_t count;
};

/* Called only after a successful append to the instance's private Hash. */
void rn_shape_append(rn_State *L, Instance *instance);

Value *rn_shape_probe(rn_State *L, const FieldShape *node, Hash *fields, String *name);
Value *rn_untracked_slot(Hash *fields, const String *name);

#if !defined(__OPTIMIZE_SIZE__) && (defined(__GNUC__) || defined(__clang__))
#define RN_SHAPE_INLINE static inline __attribute__((always_inline))
#else
#define RN_SHAPE_INLINE static inline
#endif

/* Compare the actual name, even for colliding hashes or stale hints. The
 * common short cases have constant lengths for inline comparisons. */
RN_SHAPE_INLINE bool rn_ivar_matches(const Entry *entry, const String *name)
{
    if (entry->key.type != RN_SYMBOL || !entry->key.as.str) return false;
    const String *key = entry->key.as.str;
    if (key == name) return true;
    if (key->len != name->len) return false;
    switch (name->len) {
    case 2: return memcmp(key->data, name->data, 2) == 0;
    case 3: return memcmp(key->data, name->data, 3) == 0;
    case 4: return memcmp(key->data, name->data, 4) == 0;
    default:
        return key->hash == name->hash && !memcmp(key->data, name->data, name->len);
    }
}

/* Callers check for an instance, its ivar table and a short key.
 * The hint is only an index, never a pointer. Borrow the result only for
 * the immediate read or write, before any mutation or Ruby call. */
RN_SHAPE_INLINE Value *rn_shape_cached(rn_State *L, const Instance *instance, String *name)
{
    const struct ShapeTable *table = L->shapes;
    if (!table) return NULL;
    uint32_t id = instance->shape - table->base;
    if (!id || id > table->count) return NULL;
    Hash *fields = instance->ivars;
    if (fields->len > SHAPE_FIELDS) return NULL;
    unsigned index = fields->len == 1 ? 1 : name->ivar_hint;
    if (index && index <= fields->len) {
        Entry *entry = &fields->entries[index - 1];
        if (rn_ivar_matches(entry, name)) {
            ++L->stats.shape_hits;
            return &entry->value;
        }
    }
    return rn_shape_probe(L, &table->nodes[id], fields, name);
}

#undef RN_SHAPE_INLINE
#endif
