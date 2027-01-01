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

static bool transform(RN_METHOD_ARGS)
{
    Hash *src = recv.as.hash;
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
    if (merge && !inplace) dst->defaults = src->defaults;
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
