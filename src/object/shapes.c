#include "shapes.h"
#include <stdlib.h>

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
    uint64_t hash;
    uint8_t parent, depth;
    uint8_t slots[SHAPE_FIELDS]; /* One-based entry indices, zero if empty. */
} FieldShape;

struct ShapeTable {
    FieldShape nodes[SHAPE_LIMIT + 1];
    uint8_t transitions[SHAPE_BUCKETS];
    uint32_t base;
    uint8_t count;
};

static struct ShapeTable *shape_table(rn_State *L)
{
    if (L->shapes) return L->shapes;
    const size_t bytes = sizeof(struct ShapeTable);
    /* This cache is optional. Leave small states and tight quotas alone.
     * Allocation failure must not turn a completed assignment into an
     * exception or erase a pending guest error. */
    if (L->status != RN_OK || bytes > L->config.memory_limit / 64 ||
        bytes > (L->config.memory_limit - L->stats.memory_used) / 4 ||
        L->stats.shape_count > UINT32_MAX - SHAPE_LIMIT) return NULL;
    if (!rn_reserve(L, bytes)) return NULL;
    struct ShapeTable *table = calloc(1, bytes);
    if (!table) {
        rn_release(L, bytes);
        return NULL;
    }
    table->base = (uint32_t)L->stats.shape_count;
    L->shapes = table;
    return table;
}

void rn_shapes_free(rn_State *L)
{
    if (L->shapes) {
        free(L->shapes);
        L->shapes = NULL;
        rn_release(L, sizeof(struct ShapeTable));
    }
}

static uint32_t shape_transition(rn_State *L, const Instance *instance)
{
    const Hash *fields = instance->ivars;
    if (!fields || !fields->len || fields->len > SHAPE_FIELDS) return 0;
    const Value key = fields->entries[fields->len - 1].key;
    if (key.type != RN_SYMBOL || key.as.str->len >= 64) return 0;
    if (fields->len > 1 && (!instance->shape || !L->shapes)) return 0;
    struct ShapeTable *table = shape_table(L);
    if (!table) return 0;
    uint32_t parent = 0;
    if (fields->len > 1) {
        parent = instance->shape - table->base;
        if (!parent || parent > table->count ||
            table->nodes[parent].depth != fields->len - 1) return 0;
    }
    uint64_t hash = key.as.str->hash;
    unsigned bucket = (unsigned)(hash ^ (hash >> 32) ^ (parent * 167u)) & (SHAPE_BUCKETS - 1);
    for (unsigned probe = 0; probe < SHAPE_PROBES; ++probe) {
        uint8_t id = table->transitions[bucket];
        if (!id) {
            if (table->count == SHAPE_LIMIT) return 0;
            id = (uint8_t)(table->count + 1);
            FieldShape *node = &table->nodes[id];
            *node = table->nodes[parent];
            node->hash = hash;
            node->parent = (uint8_t)parent;
            node->depth = (uint8_t)fields->len;
            unsigned pos = (unsigned)hash & (SHAPE_FIELDS - 1);
            /* At most depth-1 slots are occupied in the parent. */
            for (unsigned i = 1; i < node->depth && node->slots[pos]; ++i)
                pos = (pos + 1) & (SHAPE_FIELDS - 1);
            if (node->slots[pos]) return 0;
            node->slots[pos] = node->depth;
            table->count = id;
            table->transitions[bucket] = id;
            ++L->stats.shape_count;
            return table->base + id;
        }
        const FieldShape *node = &table->nodes[id];
        if (node->parent == parent && node->hash == hash) return table->base + id;
        bucket = (bucket + 1) & (SHAPE_BUCKETS - 1);
    }
    return 0;
}

void rn_shape_append(rn_State *L, Instance *instance)
{
    instance->shape = shape_transition(L, instance);
}

static inline Value *shape_match(rn_State *L, Entry *entry, const String *name)
{
    if (entry->key.type != RN_SYMBOL) return NULL;
    const String *s = entry->key.as.str;
    if (s != name && (s->hash != name->hash || s->len != name->len ||
                      memcmp(s->data, name->data, name->len))) return NULL;
    ++L->stats.shape_hits;
    return &entry->value;
}

/* Borrowed only until the next mutation, collection or call into Ruby.
 * No hash match alone is trusted. Even a full 64-bit collision must
 * agree with the actual symbol in this particular instance. */
Value *rn_shape_slot(rn_State *L, Value self, String *name)
{
    if (self.type != RN_OBJECT || !self.as.instance || !name || name->len >= 64)
        return NULL;
    const Instance *instance = self.as.instance;
    const struct ShapeTable *table = L->shapes;
    if (!table || !instance->shape) return NULL;
    uint32_t id = instance->shape - table->base;
    if (!id || id > table->count) return NULL;
    Hash *fields = instance->ivars;
    if (!fields) return NULL;
    /* A one-field layout has only one possible position. */
    if (fields->len == 1) return shape_match(L, fields->entries, name);
    const FieldShape *node = &table->nodes[id];
    if (fields->len != node->depth) return NULL;
    unsigned pos = (unsigned)name->hash & (SHAPE_FIELDS - 1);
    for (unsigned probe = 0; probe < SHAPE_FIELDS; ++probe) {
        uint8_t index = node->slots[pos];
        if (!index || index > fields->len) return NULL;
        Value *slot = shape_match(L, &fields->entries[index - 1], name);
        if (slot) return slot;
        pos = (pos + 1) & (SHAPE_FIELDS - 1);
    }
    return NULL;
}
