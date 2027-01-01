#include "sequence.h"
#include "collections/local.h"

/* Keep at most k records for min(k) and max(k), including their keys when
 * ordered by a block. The least desirable retained item is at the root.
 * Both the heap and the incoming item stay rooted during guest callbacks. */
typedef struct {
    Array *records;
    size_t stride;
    int worst;
    Value comparator;
} Selection;

static void selection_swap(rn_State *L, const Selection *s, size_t a, size_t b)
{
    Value *left = s->records->items + a * s->stride;
    Value *right = s->records->items + b * s->stride;
    for (size_t i = 0; i < s->stride; ++i) {
        rn_gc_preserve(L, left[i]);
        rn_gc_preserve(L, right[i]);
        Value tmp = left[i];
        left[i] = right[i];
        right[i] = tmp;
    }
}

static Value selection_key(const Selection *s, size_t i)
{
    return s->records->items[(i + 1) * s->stride - 1];
}

static bool selection_cmp(rn_State *L, const Selection *s, Value a, size_t i, int *sign)
{
    return rn_tick(L) && col_sort_compare(L, a, selection_key(s, i), s->comparator, sign);
}

/* Only private indices cross a comparison. Advancing one level on every
 * swap bounds the cost even for a block with inconsistent comparisons. */
static bool sift_down(rn_State *L, const Selection *s, size_t i, size_t n)
{
    while (i < n / 2) {
        size_t child = 2 * i + 1;
        int sign;
        if (child + 1 < n) {
            if (!selection_cmp(L, s, selection_key(s, child + 1), child, &sign)) return false;
            if (sign == s->worst) ++child;
        }
        if (!selection_cmp(L, s, selection_key(s, child), i, &sign)) return false;
        if (sign != s->worst) break;
        selection_swap(L, s, child, i);
        i = child;
    }
    return true;
}

static bool selection_heap(rn_State *L, const Selection *s, size_t n)
{
    for (size_t i = n / 2; i; --i)
        if (!sift_down(L, s, i - 1, n)) return false;
    return true;
}

bool rn_seq_order(rn_State *L, Cursor c, Value block, size_t limit, Value *out)
{
    bool by = c.op == MIN_BY || c.op == MAX_BY || c.op == SORT_BY;
    bool sort = c.op == SORT || c.op == SORT_BY;
    Array *records = rn_array(L, 0);
    if (!records || !rn_push(L, rn_obj(RN_ARRAY, records))) return false;
    Selection s = {records, by ? 2u : 1u, c.op == MAX || c.op == MAX_BY ? -1 : 1,
                   by ? rn_nil() : block};
    Value *item = L->stack + L->top;
    if (!rn_push(L, rn_nil()) || !rn_push(L, rn_nil())) return false;
    Value *key = item + s.stride - 1;
    size_t n = 0;
    while ((sort || limit) && rn_seq_advance(L, &c, item)) {
        if (by) {
            if (c.with_index) {
                Value index = rn_int((int64_t)(c.reverse ? c.index : c.index - 1));
                if (!rn_binary(L, OP_ADD, index, c.offset, key)) return false;
            }
            if (!rn_call_proc(L, block, c.with_index ? 2 : 1, item, key)) return false;
        }
        if (sort || n < limit) {
            if (!rn_array_push(L, records, *item) ||
                (by && !rn_array_push(L, records, *key))) return false;
            ++n;
            if (!sort && n == limit && !selection_heap(L, &s, n)) return false;
        } else {
            int sign;
            if (!selection_cmp(L, &s, *key, 0, &sign)) return false;
            if (sign == -s.worst) {
                if (!rn_array_set(L, records, 0, *item) ||
                    (by && !rn_array_set(L, records, 1, *key)) ||
                    !sift_down(L, &s, 0, n)) return false;
            }
        }
        if (!(c.index & 255u)) rn_safepoint(L);
    }
    if (L->status != RN_OK) return false;
    if (sort) return col_sort_records(L, records, block, by, out);
    if (n < limit && !selection_heap(L, &s, n)) return false;
    for (size_t end = n; end > 1; --end) {
        selection_swap(L, &s, 0, end - 1);
        if (!sift_down(L, &s, 0, end - 1)) return false;
    }
    if (by) {
        if (!rn_charge(L, n)) return false;
        rn_gc_before_bulk(L, &records->obj);
        for (size_t i = 0; i < n; ++i) records->items[i] = records->items[2 * i];
        records->len = n;
    }
    *out = rn_obj(RN_ARRAY, records);
    return true;
}
