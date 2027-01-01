#include "local.h"

/* Comparators can run Ruby code, allocate, raise or change the receiver.
 * Use GC-rooted private arrays and keep sorted runs bounded regardless of
 * comparator behavior. For sort_by each record is [item, cached key]. */
bool col_sort_compare(rn_State *L, Value left, Value right, Value block, int *sign)
{
    if (block.type == RN_NIL && left.type == RN_INTEGER && right.type == RN_INTEGER) {
        *sign = (left.as.i > right.as.i) - (left.as.i < right.as.i);
        return true;
    }
    Value result;
    if (block.type == RN_NIL) {
        /* Built-in comparisons can allocate temporary method names without
         * entering the VM. Both operands are rooted in the caller's records. */
        if (L->stats.memory_used >= L->gc_threshold) rn_safepoint(L);
        if (!rn_binary(L, OP_CMP, left, right, &result)) return false;
    } else {
        Value args[] = {left, right};
        if (!rn_call_proc(L, block, 2, args, &result)) return false;
    }
    if (!rn_isnum(result))
        return rn_fail(L, RN_ARGUMENT, "array comparison failed");
    *sign = rn_numeric_compare(result, rn_int(0));
    if (*sign == 2) return rn_fail(L, RN_ARGUMENT, "unordered comparison");
    return true;
}

/* The caller roots src, a private list of values or [value, key] records. */
bool col_sort_records(rn_State *L, Array *src, Value block, bool by, Value *out)
{
    const size_t len = src->len, stride = by ? 2 : 1, n = len / stride;
    if (by) block = rn_nil();
    Array *dst = NULL;
    if (len > stride) {
        dst = rn_array(L, len);
        if (!dst || !rn_push(L, rn_obj(RN_ARRAY, dst))) return false;
    }
    for (size_t width = stride; width < len; width *= 2) {
        if (!rn_charge(L, n)) return false;
        rn_gc_before_bulk(L, &dst->obj);
        dst->len = 0;
        while (dst->len < len) {
            size_t left = dst->len, mid = left + width;
            if (mid > len) mid = len;
            size_t right = mid, end = mid + width;
            if (end > len) end = len;
            while (left < mid || right < end) {
                bool first = right == end;
                if (!first && left < mid) {
                    int sign;
                    if (!col_sort_compare(L, src->items[left + stride - 1],
                                          src->items[right + stride - 1], block, &sign))
                        return false;
                    first = sign <= 0;
                }
                size_t *pos = first ? &left : &right;
                dst->items[dst->len++] = src->items[(*pos)++];
                if (by) dst->items[dst->len++] = src->items[(*pos)++];
            }
        }
        Array *tmp = src;
        src = dst;
        dst = tmp;
    }
    if (by) {
        rn_gc_before_bulk(L, &src->obj);
        for (size_t i = 0; i < len; i += 2) src->items[i / 2] = src->items[i];
        src->len = n;
    }
    *out = rn_obj(RN_ARRAY, src);
    return true;
}

static bool sort_array(rn_State *L, Array *a, Value block, bool by, bool bang, Value *out)
{
    const size_t n = a->len, stride = by ? 2 : 1;
    if (!rn_charge(L, n)) return false;
    if (n > SIZE_MAX / sizeof(Value) / stride)
        return rn_fail(L, RN_RANGE, "sort workspace too large");
    size_t len = n * stride;
    Array *src = rn_array(L, len);
    if (!src || !rn_push(L, rn_obj(RN_ARRAY, src))) return false;
    if (by) {
        for (size_t i = 0; i < len; i += 2) {
            src->items[src->len++] = a->items[i / 2];
            src->items[src->len++] = rn_nil();
        }
        for (size_t i = 0; i < len; i += 2) {
            if (!rn_call_proc(L, block, 1, src->items + i, src->items + i + 1)) return false;
        }
    } else if (n) {
        memcpy(src->items, a->items, n * sizeof(Value));
        src->len = n;
    }
    if (!col_sort_records(L, src, block, by, out)) return false;
    if (bang) {
        src = out->as.array;
        if (!col_reserve(L, a, n)) return false;
        rn_gc_before_bulk(L, &a->obj);
        if (n) memcpy(a->items, src->items, n * sizeof(Value));
        a->len = n;
        *out = rn_obj(RN_ARRAY, a);
    }
    return true;
}

bool col_sort(RN_METHOD_ARGS)
{
    (void)argv;
    bool by = rn_name_is(name, "sort_by") || rn_name_is(name, "sort_by!");
    if (!by && !rn_name_is(name, "sort") && !rn_name_is(name, "sort!")) return false;
    if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
    if (by && block.type == RN_NIL) {
        if (rn_name_is(name, "sort_by")) return false; /* Enumerable returns an Enumerator. */
        return rn_fail(L, RN_RUNTIME, "expected a block");
    }
    size_t top = L->top;
    bool ok = sort_array(L, recv.as.array, block, by, name->data[name->len - 1] == '!', out);
    L->top = top;
    return ok;
}
