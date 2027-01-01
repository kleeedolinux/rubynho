#include "internal.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

static void sparse(rn_State *L)
{
    Array *a = rn_array(L, 0);
    assert(a && rn_array_set(L, a, 64, rn_int(7)));
    assert(a->len == 65 && rn_equal(rn_array_get(a, -1), rn_int(7)));
    for (int i = 0; i < 64; ++i) assert(rn_array_get(a, i).type == RN_NIL);
    assert(rn_array_set(L, a, -65, rn_int(4)));
    assert(rn_equal(rn_array_get(a, 0), rn_int(4)));
    const int64_t bad[] = {-66, INT64_MIN, INT64_MAX};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        assert(rn_array_get(a, bad[i]).type == RN_NIL);
        assert(!rn_array_set(L, a, bad[i], rn_nil()));
        assert(rn_status(L) == RN_RANGE && a->len == 65);
        rn_clearerror(L);
    }
}

static void ordered(rn_State *L)
{
    Hash *h = rn_hash(L);
    assert(h && rn_push(L, rn_obj(RN_HASH, h)));
    for (int i = 0; i < 513; ++i) assert(rn_hash_set(L, h, rn_int(i), rn_int(i)));
    for (int i = 512; i >= 0; --i) assert(rn_hash_set(L, h, rn_int(i), rn_int(-i)));
    assert(h->len == 513);
    for (int i = 0; i < 513; ++i) {
        assert(rn_equal(h->entries[i].key, rn_int(i)));
        assert(rn_equal(rn_hash_get(h, rn_int(i)), rn_int(-i)));
    }
    Value found;
    assert(rn_equal(rn_int(1), rn_float(1.0)));
    assert(!rn_hash_find(h, rn_float(1.0), &found));
    assert(rn_hash_set(L, h, rn_nil(), rn_nil()));
    assert(rn_hash_find(h, rn_nil(), &found) && found.type == RN_NIL);
    Value text = rn_str(L, "a\0b", 3);
    assert(rn_hash_set(L, h, text, rn_int(9)));
    Value stored = h->entries[h->len - 1].key;
    assert(stored.as.str->frozen && stored.as.str != text.as.str);
    assert(rn_hash_set(L, h, text, rn_int(9)));
    assert(h->entries[h->len - 1].key.as.str == stored.as.str);
    rn_gc(L);
    assert(rn_equal(rn_hash_get(h, rn_str(L, "a\0b", 3)), rn_int(9)));
    assert(!rn_hash_find(h, rn_str(L, "a", 1), &found));
    assert(!rn_hash_find(h, rn_symbol(L, "a\0b", 3), &found));
    size_t bytes = rn_stats(L).memory_used;
    assert(rn_hash_find_bytes(h, "a\0b", 3, RN_STRING, &found));
    assert(rn_equal(found, rn_int(9)));
    assert(!rn_hash_find_bytes(h, "a\0b", 3, RN_SYMBOL, &found));
    assert(found.type == RN_NIL && rn_stats(L).memory_used == bytes);
    assert(rn_pop(L, 1));
}

static void quota(rn_State *L)
{
    Hash *h = rn_hash(L);
    Array *a = rn_array(L, 1);
    assert(h && a && rn_push(L, rn_obj(RN_ARRAY, a)) && rn_push(L, rn_obj(RN_HASH, h)));
    assert(rn_array_push(L, a, rn_int(1)));
    assert(rn_hash_set(L, h, rn_int(0), rn_bool(true)));
    size_t n = h->cap;
    for (size_t i = 1; i < n; ++i)
        assert(rn_hash_set(L, h, rn_int((int64_t)i), rn_bool(true)));

    /* Claim the remaining quota so both growth operations must fail. */
    size_t spare = L->config.memory_limit - rn_stats(L).memory_used;
    assert(rn_reserve(L, spare));
    assert(!rn_array_set(L, a, (int64_t)a->cap, rn_nil()));
    assert(rn_status(L) == RN_MEMORY && a->len == 1);
    rn_clearerror(L);
    assert(!rn_hash_set(L, h, rn_nil(), rn_nil()));
    assert(rn_status(L) == RN_MEMORY && h->len == n);
    rn_clearerror(L);
    rn_release(L, spare);
    assert(rn_equal(rn_array_get(a, 0), rn_int(1)));
    assert(rn_equal(rn_hash_get(h, rn_int(0)), rn_bool(true)));
    assert(rn_hash_set(L, h, rn_nil(), rn_nil()));
    assert(rn_pop(L, 2));
}

static void cycles(rn_State *L)
{
    Hash *table = rn_hash(L);
    assert(table && rn_push(L, rn_obj(RN_HASH, table)));
    Array *a = rn_array(L, 0), *b = rn_array(L, 0);
    Value left = rn_obj(RN_ARRAY, a), right = rn_obj(RN_ARRAY, b);
    assert(a && b && rn_array_push(L, a, left) && rn_array_push(L, b, right));
    assert(rn_equal(left, right));
    assert(rn_array_push(L, b, rn_int(1)) && !rn_equal(left, right));
    assert(rn_table_set(L, table, rn_string(L, "ref", 3), left));
    rn_gc(L);
    Value ref = rn_table_get(table, rn_string(L, "ref", 3));
    assert(ref.type == RN_ARRAY && ref.as.array == a);
    assert(rn_equal(rn_array_get(a, 0), left));
    size_t live = rn_stats(L).memory_used;
    assert(rn_pop(L, 1));
    rn_gc(L);
    assert(rn_stats(L).memory_used < live);
}

static void embedded(rn_State *L)
{
    rn_gc(L);
    size_t idle = rn_stats(L).memory_used;
    Array *a = rn_array(L, 1);
    assert(a && rn_array_embedded(a) && rn_push(L, rn_obj(RN_ARRAY, a)));
    assert(rn_array_push(L, a, rn_str(L, "retained", 8)));
    assert(rn_array_push(L, a, rn_int(2)) && !rn_array_embedded(a));
    rn_gc(L);
    assert(rn_name_is(a->items[0].as.str, "retained"));
    assert(rn_pop(L, 1));
    assert(rn_eval(L, "a = [[1], [2]]; a.flatten!; b = [[3, 4, 5]]; b.flatten!; a + b") == RN_OK);
    rn_gc(L);
    assert(rn_len(L, -1) == 5 && rn_geti(L, -1, 4) && rn_tointeger(L, -1) == 5);
    assert(rn_pop(L, 2));
    rn_gc(L);
    assert(rn_stats(L).memory_used == idle);
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    sparse(L);
    ordered(L);
    quota(L);
    cycles(L);
    embedded(L);
    assert(rn_status(L) == RN_OK);
    rn_close(L);
    return 0;
}
