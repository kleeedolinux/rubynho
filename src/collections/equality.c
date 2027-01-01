#include "local.h"

_Static_assert(sizeof(double) == sizeof(uint64_t), "binary64 required");

/* Compare graph edges in pairs. Only a repeat on the current path closes
 * a cycle. The shared work counter also bounds DAGs with many shared edges. */
typedef struct Path {
    const Obj *left, *right;
    bool strict;
    const struct Path *previous;
} Path;

enum { COMPARE_DEPTH = 64, COMPARE_WORK = 1u << 20 };

typedef struct {
    size_t left;
    bool exhausted;
} Budget;

static bool spend(Budget *work, size_t cost)
{
    if (cost > work->left) {
        work->exhausted = true;
        work->left = 0;
        return false;
    }
    work->left -= cost;
    return true;
}

static bool compare(Value a, Value b, bool strict, const Path *path, Budget *work);

static bool compound(Value v)
{
    return v.type == RN_ARRAY || v.type == RN_HASH || v.type == RN_RANGE_VALUE;
}

/* Follow hash.c's one-based slots with the original cycle guard and
 * budget. A nested lookup via rn_hash_find would reset both for each key. */
static bool compare_hashes(const Hash *a, const Hash *b, bool strict,
                           const Path *path, Budget *work)
{
    if (a->len != b->len) return false;
    size_t mask = b->slots ? b->cap * 2 - 1 : 0;
    for (size_t i = 0; i < a->len; i++) {
        const Entry *e = &a->entries[i];
        size_t slot = (size_t)e->hash & mask;
        const Entry *found = NULL;
        for (size_t probe = 0; probe < b->len; probe++) {
            if (!spend(work, 1)) return false;
            size_t j = probe;
            if (b->slots) {
                if (!b->slots[slot]) break;
                j = b->slots[slot] - 1;
                slot = (slot + 1) & mask;
            }
            const Entry *f = &b->entries[j];
            if (e->hash == f->hash && compare(e->key, f->key, true, path, work)) {
                found = f;
                break;
            }
        }
        if (!found || !compare(e->value, found->value, strict, path, work))
            return false;
    }
    return true;
}

static bool compare(Value a, Value b, bool strict, const Path *path, Budget *work)
{
    if (!spend(work, 1)) return false;
    if (a.type != b.type)
        return !strict && rn_isnum(a) && rn_isnum(b) && rn_numeric_compare(a, b) == 0;

    switch (a.type) {
    case RN_NONE: case RN_NIL: return true;
    case RN_BOOL: return a.as.boolean == b.as.boolean;
    case RN_INTEGER: return a.as.i == b.as.i;
    case RN_FLOAT: return a.as.f == b.as.f;
    case RN_NATIVE: return a.as.native == b.as.native;
    default: break;
    }
    if (a.as.obj == b.as.obj) return true;
    if (rn_isstr(a)) {
        const String *s = a.as.str, *t = b.as.str;
        if (s->hash != t->hash || s->len != t->len || !spend(work, s->len / 64))
            return false;
        return memcmp(s->data, t->data, s->len) == 0;
    }
    if (a.type == RN_BIGINT) {
        if (!spend(work, a.as.obj->size / 64)) return false;
        return rn_numeric_compare(a, b) == 0;
    }
    if (!compound(a)) return false;

    unsigned depth = 0;
    for (const Path *p = path; p; p = p->previous) {
        if (p->left == a.as.obj && p->right == b.as.obj && p->strict == strict)
            return true;
        if (++depth == COMPARE_DEPTH) {
            work->exhausted = true;
            work->left = 0;
            return false;
        }
    }
    Path here = {a.as.obj, b.as.obj, strict, path};
    if (a.type == RN_HASH)
        return compare_hashes(a.as.hash, b.as.hash, strict, &here, work);
    if (a.type == RN_ARRAY) {
        const Array *x = a.as.array, *y = b.as.array;
        if (x->len != y->len) return false;
        for (size_t i = 0; i < x->len; i++) {
            if (!compare(x->items[i], y->items[i], strict, &here, work)) return false;
        }
        return true;
    }
    const Range *x = a.as.range, *y = b.as.range;
    return x->exclusive == y->exclusive &&
           compare(x->start, y->start, strict, &here, work) &&
           compare(x->end, y->end, strict, &here, work);
}

bool rn_equal(Value a, Value b)
{
    Budget work = {COMPARE_WORK, false};
    return compare(a, b, false, NULL, &work);
}

/* The caller already pays for the outer scalar comparison. */
static bool metered_compare(rn_State *L, Value a, Value b, bool strict, bool *out)
{
    size_t cap = L->remaining < COMPARE_WORK ? (size_t)L->remaining + 1 : COMPARE_WORK;
    Budget work = {cap, false};
    *out = compare(a, b, strict, NULL, &work);
    size_t extra = cap - work.left - 1;
    if (extra && !rn_charge(L, extra)) return false;
    if (work.exhausted) return rn_fail(L, RN_LIMIT, "comparison limit exceeded");
    return true;
}

bool col_equal_budget(rn_State *L, Value a, Value b, bool *out)
{
    return metered_compare(L, a, b, false, out);
}

bool col_eql_budget(rn_State *L, Value a, Value b, bool *out)
{
    return metered_compare(L, a, b, true, out);
}

bool col_eql(Value a, Value b)
{
    Budget work = {COMPARE_WORK, false};
    return compare(a, b, true, NULL, &work);
}

static uint64_t mix(uint64_t n)
{
    n = (n ^ (n >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    n = (n ^ (n >> 27)) * UINT64_C(0x94d049bb133111eb);
    return n ^ (n >> 31);
}

uint64_t col_tagged_hash(rn_Type type, uint64_t hash)
{
    return mix(hash ^ ((uint64_t)type * UINT64_C(0x9e3779b97f4a7c15)));
}

/* Fixed-depth sampling bounds work for recursive keys. Equal contents
 * produce the same hash regardless of aliasing or insertion order. */
static uint64_t key_hash(Value v, unsigned depth)
{
    uint64_t n = 0;
    switch (v.type) {
    case RN_NONE: case RN_NIL: case RN_NATIVE: break;
    case RN_BOOL: n = v.as.boolean; break;
    case RN_INTEGER: n = (uint64_t)v.as.i; break;
    case RN_FLOAT:
        /* Both signed zeros must select the same probe sequence. */
        if (v.as.f != 0.0) memcpy(&n, &v.as.f, sizeof n);
        break;
    case RN_STRING: case RN_SYMBOL: n = v.as.str->hash; break;
    case RN_BIGINT: n = rn_big_hash(v.as.big); break;
    case RN_ARRAY: {
        const Array *a = v.as.array;
        n = a->len;
        if (depth && a->len) {
            for (size_t i = 0; i < a->len && i < 3; i++)
                n = mix(n ^ key_hash(a->items[i], depth - 1));
            if (a->len > 3) n ^= key_hash(a->items[a->len - 1], depth - 1);
        }
        break;
    }
    case RN_HASH: {
        const Hash *h = v.as.hash;
        n = h->len;
        if (depth && h->len <= 4) {
            for (size_t i = 0; i < h->len; i++) {
                const Entry *e = &h->entries[i];
                n += mix(key_hash(e->key, depth - 1)) ^ key_hash(e->value, depth - 1);
            }
        }
        break;
    }
    case RN_RANGE_VALUE: {
        const Range *r = v.as.range;
        n = r->exclusive;
        if (depth) n ^= mix(key_hash(r->start, depth - 1)) ^ key_hash(r->end, depth - 1);
        break;
    }
    default: n = (uint64_t)(uintptr_t)v.as.obj; break;
    }
    return col_tagged_hash(v.type, n);
}

uint64_t col_hash(Value key)
{
    return key_hash(key, 3);
}
