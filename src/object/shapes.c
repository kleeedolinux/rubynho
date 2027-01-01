#include "shapes.h"
#include <stdlib.h>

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
    /* Equal fingerprints may share a layout. The low bits must match
     * the initial bucket in rn_shape_probe, which checks actual names. */
    uint32_t hash = (uint32_t)key.as.str->hash;
    unsigned bucket = (unsigned)(hash ^ (hash >> 16) ^ (parent * 167u)) & (SHAPE_BUCKETS - 1);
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
            for (unsigned i = 1; i < node->depth && (node->occupied & (1u << pos)); ++i)
                pos = (pos + 1) & (SHAPE_FIELDS - 1);
            if (node->occupied & (1u << pos)) return 0;
            node->occupied |= (uint16_t)(1u << pos);
            node->slots |= (uint64_t)(node->depth - 1) << (4 * pos);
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

Value *rn_untracked_slot(Hash *fields, const String *name)
{
    if (fields->slots || fields->len > 8) return NULL;
    for (size_t i = 0; i < fields->len; ++i) {
        Entry *entry = &fields->entries[i];
        if (rn_ivar_matches(entry, name)) return &entry->value;
    }
    return NULL;
}

/* Resolve a cold name or a receiver with a different field order. Update
 * the hint only after checking the actual symbol in the receiver's hash. */
Value *rn_shape_probe(rn_State *L, const FieldShape *node, Hash *fields, String *name)
{
    if (fields->len != node->depth) return NULL;
    unsigned pos = (unsigned)name->hash & (SHAPE_FIELDS - 1);
    for (unsigned probe = 0; probe < SHAPE_FIELDS; ++probe) {
        if (!(node->occupied & (1u << pos))) return NULL;
        unsigned index = (unsigned)(node->slots >> (4 * pos)) & 15u;
        if (index >= fields->len) return NULL;
        Entry *entry = &fields->entries[index];
        if (rn_ivar_matches(entry, name)) {
            name->ivar_hint = (uint8_t)(index + 1);
            ++L->stats.shape_hits;
            return &entry->value;
        }
        pos = (pos + 1) & (SHAPE_FIELDS - 1);
    }
    return NULL;
}

Value *rn_shape_slot(rn_State *L, Value self, String *name)
{
    if (self.type != RN_OBJECT || !self.as.instance || !name || name->len >= 64)
        return NULL;
    const Instance *instance = self.as.instance;
    if (!instance->shape || !instance->ivars) return NULL;
    return rn_shape_cached(L, instance, name);
}
