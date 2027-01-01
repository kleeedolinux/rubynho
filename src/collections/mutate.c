#include "local.h"

/* Validate and reserve once. Leaving len unchanged until the end means each
 * occurrence of the receiver in concat refers to the original sequence. */
static bool concat_arrays(rn_State *L, Array *a, int argc, const Value *argv)
{
    size_t total = a->len;
    for (int i = 0; i < argc; ++i) {
        if (argv[i].type != RN_ARRAY)
            return rn_fail(L, RN_TYPE, "expected an Array");
        size_t n = argv[i].as.array->len;
        if (n > SIZE_MAX / sizeof(Value) - total)
            return rn_fail(L, RN_RANGE, "array too large");
        total += n;
    }
    if (!rn_charge(L, (total - a->len) + (size_t)argc) ||
        !col_reserve(L, a, total)) return false;
    size_t pos = a->len;
    for (int i = 0; i < argc; ++i) {
        const Array *src = argv[i].as.array;
        if (src->len)
            memcpy(a->items + pos, src->items, src->len * sizeof(Value));
        pos += src->len;
    }
    a->len = total;
    return true;
}

static bool take_end(rn_State *L, Array *a, bool front,
                     int argc, const Value *argv, Value *out)
{
    if (argc > 1) return rn_fail(L, RN_ARGUMENT, "expected zero or one argument");
    size_t count = a->len ? 1 : 0;
    if (argc) {
        int64_t n;
        if (!col_as_index(L, argv[0], &n)) return false;
        if (n < 0) return rn_fail(L, RN_ARGUMENT, "negative array size");
        count = (uint64_t)n < a->len ? (size_t)n : a->len;
    }
    size_t left = a->len - count;
    size_t start = front ? 0 : left;
    if (count && !rn_charge(L, front ? a->len : count)) return false;
    if (argc) {
        Array *result = rn_array_copy(L, count ? a->items + start : NULL, count);
        if (!result) return false;
        *out = rn_obj(RN_ARRAY, result);
    } else {
        *out = count ? a->items[start] : rn_nil();
    }
    if (front && count) rn_gc_before_bulk(L, &a->obj);
    else if (L->gc_phase == RN_GC_MARK && !a->obj.scanned)
        for (size_t i = left; i < a->len; ++i) rn_gc_preserve(L, a->items[i]);
    if (front && count && left)
        memmove(a->items, a->items + count, left * sizeof(Value));
    a->len = left;
    return true;
}

/* Stage removals before compacting. Deep equality may exhaust the budget,
 * and self-referential elements must see the original receiver. */
static bool delete_value(rn_State *L, Array *a, Value target, Value block, Value *out)
{
    if (!rn_charge(L, a->len)) return false;
    size_t bytes = (a->len + 7) / 8;
    uint8_t local[32];
    uint8_t *bits = bytes <= sizeof local ? local : rn_resize(L, NULL, 0, bytes);
    if (!bits) return false;
    memset(bits, 0, bytes);
    bool found = false;
    Value deleted = rn_nil();
    for (size_t i = 0; i < a->len; ++i) {
        bool match;
        if (!col_equal_budget(L, a->items[i], target, &match)) {
            if (bits != local) rn_resize(L, bits, bytes, 0);
            return false;
        }
        if (match) {
            found = true;
            deleted = a->items[i];
            bits[i / 8] |= (uint8_t)(1u << (i % 8));
        }
    }
    if (found) {
        rn_gc_before_bulk(L, &a->obj);
        size_t kept = 0;
        for (size_t i = 0; i < a->len; ++i)
            if (!(bits[i / 8] & (1u << (i % 8)))) a->items[kept++] = a->items[i];
        a->len = kept;
    }
    if (bits != local) rn_resize(L, bits, bytes, 0);
    if (!found && block.type != RN_NIL) return rn_call_proc(L, block, 1, &target, out);
    *out = deleted;
    return true;
}

static void reverse_span(Value *items, size_t count)
{
    for (size_t i = 0; i < count / 2; ++i) {
        size_t j = count - i - 1;
        Value value = items[i];
        items[i] = items[j];
        items[j] = value;
    }
}

static bool rotate_array(rn_State *L, Array *a, int argc, const Value *argv,
                         bool inplace, Value *out)
{
    if (argc > 1) return rn_fail(L, RN_ARGUMENT, "expected zero or one argument");
    int64_t offset = 1;
    if (argc && !col_as_index(L, argv[0], &offset)) return false;
    if (a->len) {
        offset %= (int64_t)a->len;
        if (offset < 0) offset += (int64_t)a->len;
    } else offset = 0;
    size_t first = (size_t)offset, second = a->len - first;
    if (inplace) {
        if (first) {
            if (!rn_charge(L, a->len)) return false;
            rn_gc_before_bulk(L, &a->obj);
            reverse_span(a->items, first);
            reverse_span(a->items + first, second);
            reverse_span(a->items, a->len);
        }
        *out = rn_obj(RN_ARRAY, a);
    } else {
        if (!rn_charge(L, a->len)) return false;
        Array *result = rn_array(L, a->len);
        if (!result) return false;
        if (second) memcpy(result->items, a->items + first, second * sizeof(Value));
        if (first) memcpy(result->items + second, a->items, first * sizeof(Value));
        result->len = a->len;
        *out = rn_obj(RN_ARRAY, result);
    }
    return true;
}

bool col_mutate(RN_METHOD_ARGS)
{
    Array *a = recv.as.array;
    if (rn_name_is(name, "concat")) {
        if (!concat_arrays(L, a, argc, argv)) return false;
    } else if (rn_name_is(name, "<<") || rn_name_is(name, "push") ||
               rn_name_is(name, "append") || rn_name_is(name, "unshift") ||
               rn_name_is(name, "prepend")) {
        if (rn_name_is(name, "<<") && argc != 1)
            return rn_fail(L, RN_ARGUMENT, "expected one argument");
        bool front = rn_name_is(name, "unshift") || rn_name_is(name, "prepend");
        size_t n = (size_t)argc;
        if (n > SIZE_MAX / sizeof(Value) - a->len)
            return rn_fail(L, RN_RANGE, "array too large");
        if (n && !rn_charge(L, n + (front ? a->len : 0))) return false;
        if (n == 1 && !front) {
            if (!rn_array_push(L, a, argv[0])) return false;
        } else if (n) {
            if (!col_reserve(L, a, a->len + n)) return false;
            if (front) rn_gc_before_bulk(L, &a->obj);
            if (front && a->len)
                memmove(a->items + n, a->items, a->len * sizeof(Value));
            memcpy(a->items + (front ? 0 : a->len), argv, n * sizeof(Value));
            a->len += n;
        }
    } else if (rn_name_is(name, "pop") || rn_name_is(name, "shift")) {
        return take_end(L, a, rn_name_is(name, "shift"), argc, argv, out);
    } else if (rn_name_is(name, "clear")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        rn_gc_before_bulk(L, &a->obj);
        a->len = 0;
    } else if (rn_name_is(name, "replace")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        if (argv[0].type != RN_ARRAY) return rn_fail(L, RN_TYPE, "expected an Array");
        const Array *src = argv[0].as.array;
        if (a != src) {
            if (!rn_charge(L, src->len) || !col_reserve(L, a, src->len)) return false;
            rn_gc_before_bulk(L, &a->obj);
            if (src->len) memcpy(a->items, src->items, src->len * sizeof(Value));
            a->len = src->len;
        }
    } else if (rn_name_is(name, "delete_at")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        int64_t index;
        if (!col_as_index(L, argv[0], &index)) return false;
        if (index < 0) index += (int64_t)a->len;
        *out = rn_nil();
        if (index >= 0 && (uint64_t)index < a->len) {
            size_t pos = (size_t)index;
            size_t tail = a->len - pos - 1;
            if (!rn_charge(L, tail)) return false;
            rn_gc_before_bulk(L, &a->obj);
            *out = a->items[pos];
            if (tail) memmove(a->items + pos, a->items + pos + 1, tail * sizeof(Value));
            --a->len;
        }
        return true;
    } else if (rn_name_is(name, "delete")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        return delete_value(L, a, argv[0], block, out);
    } else if (rn_name_is(name, "reverse!")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        if (!rn_charge(L, a->len)) return false;
        rn_gc_before_bulk(L, &a->obj);
        reverse_span(a->items, a->len);
    } else if (rn_name_is(name, "rotate") || rn_name_is(name, "rotate!")) {
        return rotate_array(L, a, argc, argv, name->data[name->len - 1] == '!', out);
    } else return false;
    *out = recv;
    return true;
}

/* Re-read len and storage after yielding. A block can replace the receiver,
 * so never retain an interior pointer across a call. */
bool col_filter(RN_METHOD_ARGS)
{
    (void)argv;
    bool map = rn_name_is(name, "map!") || rn_name_is(name, "collect!");
    bool reject = rn_name_is(name, "reject!") || rn_name_is(name, "delete_if");
    if (!map && !reject && !rn_name_is(name, "select!") &&
        !rn_name_is(name, "filter!") && !rn_name_is(name, "keep_if")) return false;
    if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
    if (block.type == RN_NIL) return rn_fail(L, RN_RUNTIME, "expected a block");

    Array *a = recv.as.array;
    size_t kept = 0;
    for (size_t i = 0; i < a->len; ++i) {
        Value item = a->items[i], result;
        if (!rn_charge(L, 1) || !rn_push(L, item)) return false;
        bool ok = rn_call_proc(L, block, 1, &item, &result);
        --L->top;
        if (!ok) return false;
        if (map) {
            if (!rn_array_set(L, a, (int64_t)i, result)) return false;
        } else if (rn_truthy(result) != reject) {
            if (!rn_array_set(L, a, (int64_t)kept++, item)) return false;
        }
    }
    *out = recv;
    if (!map) {
        if (a->len == kept && name->data[name->len - 1] == '!') *out = rn_nil();
        if (kept < a->len) {
            rn_gc_before_bulk(L, &a->obj);
            a->len = kept;
        }
    }
    return true;
}
