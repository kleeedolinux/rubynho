#include "local.h"

/* Small tables skip the secondary index. Larger tables use one-based
 * positions into dense insertion-ordered entries scanned by GC. */
enum { SMALL_TABLE = 8, PROBE_LIMIT = 256 };

Hash *rn_hash(rn_State *L)
{
    return rn_alloc_obj(L, RN_HASH, sizeof(Hash));
}

/* The compact map already checked uniqueness and owns immutable names.
 * Rebuild the dense prefix in a single allocation. The first indexed
 * append still goes through grow() and pays for its rehash normally. */
Hash *col_expand_fields(rn_State *L, const Fields *small)
{
    _Static_assert((int)RN_SMALL_FIELDS <= (int)SMALL_TABLE, "field prefix needs no index");
    Hash *h = rn_hash(L);
    if (!h || !small) return h;
    size_t cap = small->cap < 2 ? 2 : small->cap;
    h->entries = rn_resize(L, NULL, 0, cap * sizeof(Entry));
    if (!h->entries) return NULL;
    h->cap = cap;
    for (size_t i = 0; i < small->len; ++i) {
        Field f = small->entries[i];
        Value key = rn_obj(RN_SYMBOL, f.name);
        h->entries[i] = (Entry){key, f.value, col_tagged_hash(RN_SYMBOL, f.name->hash)};
    }
    h->len = small->len;
    return h;
}

static bool position(const Hash *h, Value key, uint64_t hash, rn_State *L,
                     size_t *index, const char *bytes, size_t len)
{
    *index = SIZE_MAX;
    if (!h || !h->len) return true;
    size_t mask = h->cap * 2 - 1;
    size_t slot = (size_t)hash & mask;
    for (size_t i = 0; i < h->len && i < PROBE_LIMIT; ++i) {
        size_t j = i;
        if (h->slots) {
            uint32_t number = h->slots[slot];
            if (!number) break;
            j = number - 1;
            slot = (slot + 1) & mask;
            if (i && i % 16 == 0 && L && !rn_charge(L, 16)) return false;
        }
        const Entry *e = &h->entries[j];
        if (hash != e->hash || key.type != e->key.type) continue;
        bool equal;
        if (bytes) {
            const String *s = e->key.as.str;
            equal = s->len == len && memcmp(s->data, bytes, len) == 0;
        } else if (L) {
            if (!col_eql_budget(L, key, e->key, &equal)) return false;
        } else equal = col_eql(key, e->key);
        if (equal) {
            *index = j;
            break;
        }
    }
    return true;
}

size_t col_find(const Hash *h, Value key)
{
    size_t index;
    position(h, key, col_hash(key), NULL, &index, NULL, 0);
    return index;
}

bool col_lookup(rn_State *L, const Hash *h, Value key, size_t *index)
{
    return position(h, key, col_hash(key), L, index, NULL, 0);
}

static bool place(uint32_t *slots, size_t cap, uint64_t hash, size_t i)
{
    size_t mask = cap * 2 - 1;
    size_t slot = (size_t)hash & mask;
    for (unsigned n = 0; n < PROBE_LIMIT; ++n) {
        if (!slots[slot]) {
            slots[slot] = (uint32_t)(i + 1);
            return true;
        }
        slot = (slot + 1) & mask;
    }
    return false;
}

/* Called only for deletions. Reinserting a subsequence in original order
 * cannot increase any surviving entry's probe count. */
void col_reindex(Hash *h)
{
    if (!h->slots) return;
    memset(h->slots, 0, h->cap * 2 * sizeof(uint32_t));
    for (size_t i = 0; i < h->len; ++i)
        place(h->slots, h->cap, h->entries[i].hash, i);
}

bool col_remove(rn_State *L, Hash *h, size_t i)
{
    if (!h || i >= h->len) return false;
    rn_gc_before_bulk(L, &h->obj);
    size_t tail = --h->len - i;
    if (tail) memmove(h->entries + i, h->entries + i + 1, tail * sizeof(Entry));
    col_reindex(h);
    return true;
}

static bool grow(rn_State *L, Hash *h)
{
    if (h->cap > SIZE_MAX / sizeof(Entry) / 2 || h->cap > UINT32_MAX / 2)
        return rn_fail(L, RN_RANGE, "hash too large");
    size_t cap = h->cap ? h->cap * 2 : 2;
    uint32_t *slots = NULL;
    size_t bytes = cap * 2 * sizeof(uint32_t);
    if (cap > SMALL_TABLE) {
        if (!rn_charge(L, h->len)) return false;
        slots = rn_resize(L, NULL, 0, bytes);
        if (!slots) return false;
        memset(slots, 0, bytes);
        for (size_t i = 0; i < h->len; ++i) {
            if (!place(slots, cap, h->entries[i].hash, i)) {
                rn_resize(L, slots, bytes, 0);
                return rn_fail(L, RN_LIMIT, "hash collision limit exceeded");
            }
        }
    }
    Entry *entries = rn_resize(L, h->entries, h->cap * sizeof(Entry), cap * sizeof(Entry));
    if (!entries) {
        if (slots) rn_resize(L, slots, bytes, 0);
        return false;
    }
    if (h->slots) rn_resize(L, h->slots, h->cap * 2 * sizeof(uint32_t), 0);
    h->slots = slots;
    h->entries = entries;
    h->cap = cap;
    return true;
}

bool rn_hash_set(rn_State *L, Hash *h, Value key, Value value)
{
    if (!h) return rn_fail(L, RN_API, "missing hash");
    uint64_t hash = col_hash(key);
    size_t i;
    if (!position(h, key, hash, L, &i, NULL, 0)) return false;
    if (i != SIZE_MAX) {
        rn_gc_preserve(L, h->entries[i].value);
        h->entries[i].value = value;
        return true;
    }
    /* Ruby hashes retain a frozen snapshot of mutable String keys.
     * Replacing a value preserves both the original key and its order. */
    if (rn_isstr(key) && !key.as.str->frozen) {
        const String *s = key.as.str;
        if (!rn_charge(L, 1 + s->len / 32)) return false;
        String *copy = rn_string(L, s->data, s->len);
        if (!copy) return false;
        copy->frozen = true;
        key = rn_obj(key.type, copy);
    }
    if (h->len == h->cap && !grow(L, h)) return false;
    if (h->slots && !place(h->slots, h->cap, hash, h->len))
        return rn_fail(L, RN_LIMIT, "hash collision limit exceeded");
    h->entries[h->len++] = (Entry){key, value, hash};
    return true;
}

bool rn_hash_find(const Hash *h, Value key, Value *out)
{
    size_t i = col_find(h, key);
    if (out) *out = i == SIZE_MAX ? rn_nil() : h->entries[i].value;
    return i != SIZE_MAX;
}

Value rn_hash_get(const Hash *h, Value key)
{
    Value result;
    rn_hash_find(h, key, &result);
    return result;
}

bool rn_table_set(rn_State *L, Hash *h, String *name, Value v)
{
    if (!name) return rn_fail(L, RN_API, "missing name");
    /* All method definitions, aliases and undefinitions use this path. */
    rn_invalidate_dispatch(L);
    return rn_hash_set(L, h, rn_obj(RN_SYMBOL, name), v);
}

static bool find_bytes(const Hash *h, const char *data, size_t len, rn_Type type,
                       uint64_t string_hash, Value *out)
{
    size_t i;
    Value tag = {.type = type};
    position(h, tag, col_tagged_hash(type, string_hash), NULL, &i, data, len);
    if (out) *out = i == SIZE_MAX ? rn_nil() : h->entries[i].value;
    return i != SIZE_MAX;
}

bool rn_hash_find_bytes(const Hash *h, const char *data, size_t len, rn_Type type, Value *out)
{
    if (!h || !h->len || (len && !data) || (type != RN_SYMBOL && type != RN_STRING)) {
        if (out) *out = rn_nil();
        return false;
    }
    if (!data) data = "";
    return find_bytes(h, data, len, type, rn_string_hash(data, len), out);
}

Value rn_table_get(const Hash *h, const String *name)
{
    if (!name || !h || !h->len) return rn_nil();
    Value out;
    find_bytes(h, name->data, name->len, RN_SYMBOL, name->hash, &out);
    return out;
}
