#include "local.h"

static bool pairs(rn_State *L, const Hash *src, Value *out)
{
    if (!rn_charge(L, src->len)) return false;
    Array *rows = rn_array(L, src->len);
    if (!rows) return false;
    for (size_t i = 0; i < src->len; ++i) {
        Array *pair = rn_array(L, 2);
        if (!pair) return false;
        pair->items[0] = src->entries[i].key;
        pair->items[1] = src->entries[i].value;
        pair->len = 2;
        rows->items[rows->len++] = rn_obj(RN_ARRAY, pair);
    }
    *out = rn_obj(RN_ARRAY, rows);
    return true;
}

/* A callback can clear or grow either hash. Copy entries by value and keep
 * the key and arguments reachable even if the block removes their entries. */
static bool merge_into(rn_State *L, Hash *dst, const Hash *src, Value block)
{
    size_t count = src->len;
    if (!rn_charge(L, count)) return false;
    for (size_t i = 0; i < count && i < src->len; ++i) {
        Entry e = src->entries[i];
        size_t index = SIZE_MAX;
        if (block.type != RN_NIL && !col_lookup(L, dst, e.key, &index)) return false;
        if (index != SIZE_MAX) {
            Value old = dst->entries[index].value;
            const size_t top = L->top;
            if (!rn_push(L, e.key) || !rn_push(L, old) || !rn_push(L, e.value) ||
                !rn_call_proc(L, block, 3, L->stack + top, &e.value)) return false;
            L->top = top;
        }
        if (!rn_hash_set(L, dst, e.key, e.value)) return false;
    }
    return true;
}

static bool transform_keys(rn_State *L, Hash *dst, const Hash *src,
                           const Hash *map, Value block)
{
    size_t count = src->len;
    if (!rn_charge(L, count)) return false;
    for (size_t i = 0; i < count && i < src->len; ++i) {
        Entry e = src->entries[i];
        Value key;
        size_t index = SIZE_MAX;
        if (map && !col_lookup(L, map, e.key, &index)) return false;
        if (index != SIZE_MAX) key = map->entries[index].value;
        else {
            key = e.key;
            if (block.type != RN_NIL) {
                const size_t top = L->top;
                if (!rn_push(L, e.value) || !rn_push(L, e.key) ||
                    !rn_call_proc(L, block, 1, L->stack + top + 1, &key)) return false;
                L->top = top;
            }
        }
        if (!rn_hash_set(L, dst, key, e.value)) return false;
    }
    return true;
}

/* Validate and build the replacement before editing the receiver. Keep
 * object identity, GC links and the source's default value or default proc. */
static bool hash_replace(rn_State *L, Hash *h, Hash *source)
{
    if (h == source) return true;
    /* Matching capacities have the same probe mask. Reuse both buffers
     * for repeated replacements, with no allocations or rehashing. */
    if (h->cap == source->cap && source->len >= source->cap / 2) {
        size_t slots = h->slots ? h->cap * 2 : 0;
        if (!rn_charge(L, source->len + slots)) return false;
        rn_gc_before_bulk(L, &h->obj);
        if (source->len) memcpy(h->entries, source->entries, source->len * sizeof(Entry));
        if (slots) memcpy(h->slots, source->slots, slots * sizeof(uint32_t));
        h->len = source->len;
        h->defaults = source->defaults;
        return true;
    }
    Hash *copy = rn_hash(L);
    if (!copy || !merge_into(L, copy, source, rn_nil())) return false;
    rn_gc_before_bulk(L, &h->obj);
    rn_resize(L, h->entries, h->cap * sizeof(Entry), 0);
    if (h->slots) rn_resize(L, h->slots, h->cap * 2 * sizeof(uint32_t), 0);
    h->entries = copy->entries;
    h->slots = copy->slots;
    h->len = copy->len;
    h->cap = copy->cap;
    h->defaults = source->defaults;
    copy->entries = NULL;
    copy->slots = NULL;
    copy->len = copy->cap = 0;
    return true;
}

static bool hash_subset(rn_State *L, Hash *a, Hash *b, bool strict, Value *out)
{
    *out = rn_bool(false);
    if (a->len > b->len || (strict && a->len == b->len)) return true;
    size_t count = a->len;
    String *eq = NULL;
    for (size_t i = 0; i < count && i < a->len; ++i) {
        size_t j;
        bool equal;
        Entry e = a->entries[i];
        if (!rn_charge(L, 1) || !col_lookup(L, b, e.key, &j)) return false;
        if (j == SIZE_MAX) return true;
        if (!col_item_equal(L, e.value, b->entries[j].value, rn_nil(), &eq, &equal)) return false;
        if (!equal) return true;
    }
    *out = rn_bool(true);
    return true;
}

/* Flatten one level without allocating an array for every pair. Any
 * further levels share the bounded, cycle-aware Array traversal. */
static bool hash_flatten(rn_State *L, Hash *h, int argc, const Value *argv, Value *out)
{
    if (argc > 1) return rn_fail(L, RN_ARGUMENT, "expected zero or one argument");
    int64_t depth = 1;
    if (argc && !col_as_index(L, argv[0], &depth)) return false;
    if (!depth) return pairs(L, h, out);
    if (!rn_charge(L, h->len * 2)) return false;
    Array *items = rn_array(L, h->len * 2);
    if (!items) return false;
    for (size_t i = 0; i < h->len; ++i) {
        items->items[items->len++] = h->entries[i].key;
        items->items[items->len++] = h->entries[i].value;
    }
    if (depth != 1 && !col_flatten(L, items, depth > 1 ? depth - 1 : -1, true, out))
        return false;
    *out = rn_obj(RN_ARRAY, items);
    return true;
}

static bool compact_hash(rn_State *L, Hash *h, Value *out)
{
    if (!rn_charge(L, h->len)) return false;
    size_t keep = 0;
    while (keep < h->len && h->entries[keep].value.type != RN_NIL) ++keep;
    if (keep == h->len) {
        *out = rn_nil();
        return true;
    }
    if (h->slots && !rn_charge(L, h->cap * 2 + h->len)) return false;
    rn_gc_before_bulk(L, &h->obj);
    for (size_t i = keep + 1; i < h->len; ++i)
        if (h->entries[i].value.type != RN_NIL) h->entries[keep++] = h->entries[i];
    h->len = keep;
    col_reindex(h);
    *out = rn_obj(RN_HASH, h);
    return true;
}

static bool transform(RN_METHOD_ARGS)
{
    Hash *src = recv.as.hash;
    if (rn_name_is(name, "flatten")) return hash_flatten(L, src, argc, argv, out);
    if (rn_name_is(name, "compact!")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        return compact_hash(L, src, out);
    }
    bool less = rn_name_is(name, "<") || rn_name_is(name, "<=");
    bool more = rn_name_is(name, ">") || rn_name_is(name, ">=");
    if (less || more || rn_name_is(name, "replace")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        Hash *other;
        if (!col_to_hash(L, argv[0], &other)) return false;
        if (less || more)
            return hash_subset(L, less ? src : other, less ? other : src, name->len == 1, out);
        *out = recv;
        return hash_replace(L, src, other);
    }
    bool inplace = rn_name_is(name, "merge!") || rn_name_is(name, "update");
    bool merge = inplace || rn_name_is(name, "merge");
    bool keys = rn_name_is(name, "transform_keys");
    bool values = rn_name_is(name, "transform_values");
    bool slice = rn_name_is(name, "slice");
    bool except = rn_name_is(name, "except");
    bool compact = rn_name_is(name, "compact");
    bool invert = rn_name_is(name, "invert");
    bool rows = rn_name_is(name, "to_a");
    if (!merge && !keys && !values && !slice && !except && !compact && !invert && !rows)
        return false;
    if (!merge && !slice && !except && argc > (keys ? 1 : 0))
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
    if (rows) return pairs(L, src, out);
    if ((values || (keys && !argc)) && block.type == RN_NIL)
        return rn_fail(L, RN_RUNTIME, "expected a block");
    if (keys && argc && argv[0].type != RN_HASH)
        return rn_fail(L, RN_TYPE, "expected a Hash");

    Hash *dst = inplace ? src : rn_hash(L);
    if (!dst) return false;
    if ((merge && !inplace) || compact) dst->defaults = src->defaults;
    *out = rn_obj(RN_HASH, dst);
    if (block.type != RN_NIL && !rn_push(L, *out)) return false;
    if (merge || values) {
        if (!inplace && !merge_into(L, dst, src, rn_nil())) return false;
        if (values) {
            /* The copy is private, so the block may mutate the source freely. */
            for (size_t i = 0; i < dst->len; ++i) {
                Value *v = &dst->entries[i].value;
                Value arg = *v, result;
                if (!rn_call_proc(L, block, 1, &arg, &result)) return false;
                rn_gc_preserve(L, arg);
                *v = result;
            }
        }
        for (int i = 0; i < argc; ++i) {
            if (argv[i].type != RN_HASH) return rn_fail(L, RN_TYPE, "expected a Hash");
            if (!merge_into(L, dst, argv[i].as.hash, block)) return false;
        }
        return true;
    }
    if (keys)
        return transform_keys(L, dst, src, argc ? argv[0].as.hash : NULL, block);

    if (!rn_charge(L, (size_t)argc)) return false;
    if (slice) {
        for (int i = 0; i < argc; ++i) {
            size_t index;
            if (!col_lookup(L, src, argv[i], &index)) return false;
            if (index != SIZE_MAX &&
                !rn_hash_set(L, dst, argv[i], src->entries[index].value)) return false;
        }
        return true;
    }
    if (!rn_charge(L, src->len)) return false;
    Hash *excluded = NULL;
    if (except && argc) {
        excluded = rn_hash(L);
        if (!excluded) return false;
        for (int i = 0; i < argc; ++i)
            if (!rn_hash_set(L, excluded, argv[i], rn_bool(true))) return false;
    }
    for (size_t i = 0; i < src->len; ++i) {
        Entry e = src->entries[i];
        if (compact && e.value.type == RN_NIL) continue;
        if (excluded) {
            size_t index;
            if (!col_lookup(L, excluded, e.key, &index)) return false;
            if (index != SIZE_MAX) continue;
        }
        if (!rn_hash_set(L, dst, invert ? e.value : e.key, invert ? e.key : e.value))
            return false;
    }
    return true;
}

bool col_hash_transform(RN_METHOD_ARGS)
{
    const size_t top = L->top;
    bool ok = transform(L, recv, name, argc, argv, block, out);
    L->top = top;
    return ok;
}
