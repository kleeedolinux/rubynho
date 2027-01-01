#include "local.h"

/* Walk nested arrays without recursing on the host stack. A finite level
 * permits revisiting an ancestor, while unrestricted flatten rejects cycles. */
bool col_flatten(rn_State *L, Array *a, int64_t limit, bool bang, Value *out)
{
    if (!rn_charge(L, a->len)) return false;
    size_t prefix = 0;
    if (!limit) prefix = a->len;
    while (prefix < a->len && a->items[prefix].type != RN_ARRAY) ++prefix;
    if (bang && prefix == a->len) {
        *out = rn_nil();
        return true;
    }
    Array *result = rn_array(L, a->len);
    if (!result) return false;
    if (prefix) memcpy(result->items, a->items, prefix * sizeof(Value));
    result->len = prefix;

    struct Cursor { Array *array; size_t index; };
    struct Cursor path[RN_MAX_DEPTH + 1];
    path[0] = (struct Cursor){a, prefix};
    unsigned depth = 0;
    for (;;) {
        struct Cursor *cur = &path[depth];
        if (cur->index == cur->array->len) {
            if (!depth) break;
            --depth;
            continue;
        }
        Value item = cur->array->items[cur->index++];
        if (item.type != RN_ARRAY || (int64_t)depth == limit) {
            if (!rn_array_push(L, result, item)) return false;
            continue;
        }
        if (limit < 0) {
            for (unsigned j = 0; j <= depth; ++j)
                if (path[j].array == item.as.array)
                    return rn_fail(L, RN_ARGUMENT, "tried to flatten recursive array");
        }
        if (depth == RN_MAX_DEPTH)
            return rn_fail(L, RN_LIMIT, "array nesting limit exceeded");
        if (!rn_charge(L, item.as.array->len)) return false;
        path[++depth] = (struct Cursor){item.as.array, 0};
    }

    /* Commit only after successful traversal, preserving receiver identity. */
    if (bang) {
        rn_gc_before_bulk(L, &a->obj);
        if (rn_array_embedded(result)) {
            /* Its initial capacity was a->len. The receiver already fits. */
            if (result->len) memcpy(a->items, result->items, result->len * sizeof(Value));
            a->len = result->len;
        } else {
            if (!rn_array_embedded(a)) rn_resize(L, a->items, a->cap * sizeof(Value), 0);
            a->items = result->items;
            a->cap = result->cap;
            a->len = result->len;
            result->items = NULL;
            result->cap = result->len = 0;
        }
    }
    *out = rn_obj(RN_ARRAY, bang ? a : result);
    return true;
}

static bool transpose(rn_State *L, const Array *a, Value *out)
{
    if (!rn_charge(L, a->len)) return false;
    size_t width = 0;
    for (size_t i = 0; i < a->len; ++i) {
        if (a->items[i].type != RN_ARRAY)
            return rn_fail(L, RN_TYPE, "expected an Array");
        size_t n = a->items[i].as.array->len;
        if (!i) width = n;
        if (n != width) return rn_fail(L, RN_INDEX, "inconsistent row size");
        if (!rn_charge(L, n)) return false;
    }
    Array *result = rn_array(L, width);
    if (!result) return false;
    for (size_t j = 0; j < width; ++j) {
        Array *column = rn_array(L, a->len);
        if (!column) return false;
        for (size_t i = 0; i < a->len; ++i)
            column->items[i] = a->items[i].as.array->items[j];
        column->len = a->len;
        result->items[result->len++] = rn_obj(RN_ARRAY, column);
    }
    *out = rn_obj(RN_ARRAY, result);
    return true;
}

/* For uniq, insertion order retains the first item for each block key.
 * For to_h, the block supplies the entire key/value pair. */
static bool index_items(rn_State *L, Array *a, Hash *h, Value block, bool pairs)
{
    if (block.type == RN_NIL) {
        if (!rn_charge(L, a->len)) return false;
    } else if (!rn_push(L, rn_obj(RN_HASH, h))) return false;
    for (size_t i = 0; i < a->len; ++i) {
        Value item = a->items[i], key = item;
        if (block.type != RN_NIL) {
            /* A callback can remove this item, resize a and run the GC. */
            if (!rn_charge(L, 1) || !rn_push(L, item) ||
                !rn_call_proc(L, block, 1, &item, &key))
                return false;
            --L->top;
        }
        if (pairs) {
            if (key.type != RN_ARRAY) return rn_fail(L, RN_TYPE, "expected an Array pair");
            Array *pair = key.as.array;
            if (pair->len != 2) return rn_fail(L, RN_ARGUMENT, "expected a pair of length 2");
            if (!rn_hash_set(L, h, pair->items[0], pair->items[1])) return false;
        } else {
            size_t index;
            if (!col_lookup(L, h, key, &index) ||
                (index == SIZE_MAX && !rn_hash_set(L, h, key, item)))
                return false;
        }
    }
    return true;
}

static bool indexed(rn_State *L, Array *a, Value block, bool pairs, bool bang, Value *out)
{
    Hash *h = rn_hash(L);
    if (!h) return false;
    size_t top = L->top;
    bool ok = index_items(L, a, h, block, pairs);
    L->top = top;
    if (!ok) return false;
    if (pairs) {
        *out = rn_obj(RN_HASH, h);
        return true;
    }
    if (bang && h->len == a->len) {
        *out = rn_nil();
        return true;
    }
    if (bang) rn_gc_before_bulk(L, &a->obj);
    Array *result = bang ? a : rn_array(L, h->len);
    if (!result || !col_reserve(L, result, h->len)) return false;
    for (size_t i = 0; i < h->len; ++i) result->items[i] = h->entries[i].value;
    result->len = h->len;
    *out = rn_obj(RN_ARRAY, result);
    return true;
}

static bool zip(rn_State *L, Array *a, int argc, const Value *argv, Value block, Value *out);

bool col_transform(RN_METHOD_ARGS)
{
    Array *a = recv.as.array;
    if (rn_name_is(name, "zip")) return zip(L, a, argc, argv, block, out);
    bool bang = name->len && name->data[name->len - 1] == '!';
    if (rn_name_is(name, "flatten") || rn_name_is(name, "flatten!")) {
        if (argc > 1) return rn_fail(L, RN_ARGUMENT, "expected zero or one argument");
        int64_t limit = -1;
        if (argc && argv[0].type != RN_NIL && !col_as_index(L, argv[0], &limit)) return false;
        return col_flatten(L, a, limit, bang, out);
    }
    bool pairs = rn_name_is(name, "to_h");
    bool uniq = rn_name_is(name, "uniq") || rn_name_is(name, "uniq!");
    bool matrix = rn_name_is(name, "transpose");
    bool reverse = rn_name_is(name, "reverse");
    if (!pairs && !uniq && !matrix && !reverse &&
        !rn_name_is(name, "compact") && !rn_name_is(name, "compact!")) return false;
    if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
    if (matrix) return transpose(L, a, out);
    if (pairs || (uniq && a->len > 1)) return indexed(L, a, block, pairs, bang, out);

    if (!rn_charge(L, a->len)) return false;
    if (bang) rn_gc_before_bulk(L, &a->obj);
    Array *result = bang ? a : rn_array(L, a->len);
    if (!result) return false;
    size_t count = 0;
    for (size_t i = 0; i < a->len; ++i) {
        Value v = a->items[reverse ? a->len - 1 - i : i];
        if (reverse || uniq || v.type != RN_NIL) result->items[count++] = v;
    }
    *out = bang && count == a->len ? rn_nil() : rn_obj(RN_ARRAY, result);
    result->len = count;
    return true;
}

/* Read just one row from each operand, so a short array can be zipped
 * with a very large integer range without materializing that range. */
static bool zip_item(rn_State *L, Value column, size_t i, Value *item)
{
    *item = rn_nil();
    if (column.type == RN_ARRAY) {
        *item = rn_array_get(column.as.array, (int64_t)i);
    } else if (column.type == RN_HASH) {
        Hash *h = column.as.hash;
        if (i >= h->len) return true;
        Array *pair = rn_array(L, 2);
        if (!pair) return false;
        pair->items[0] = h->entries[i].key;
        pair->items[1] = h->entries[i].value;
        pair->len = 2;
        *item = rn_obj(RN_ARRAY, pair);
    } else {
        Range *r = column.as.range;
        if (!rn_binary(L, OP_ADD, r->start, rn_int((int64_t)i), item)) return false;
        if (r->end.type != RN_NIL && rn_numeric_compare(*item, r->end) >= !r->exclusive)
            *item = rn_nil();
    }
    return true;
}

static bool zip(rn_State *L, Array *a, int argc, const Value *argv, Value block, Value *out)
{
    for (int j = 0; j < argc; ++j) {
        if (argv[j].type == RN_ARRAY || argv[j].type == RN_HASH) continue;
        if (argv[j].type != RN_RANGE_VALUE)
            return rn_fail(L, RN_TYPE, "expected an enumerable");
        Range *r = argv[j].as.range;
        if ((r->start.type != RN_INTEGER && r->start.type != RN_BIGINT) ||
            (r->end.type != RN_NIL && !rn_isnum(r->end)))
            return rn_fail(L, RN_TYPE, "expected an integer range");
    }
    Array *rows = NULL;
    if (block.type == RN_NIL) {
        rows = rn_array(L, a->len);
        if (!rows) return false;
    }
    for (size_t i = 0; i < a->len; i++) {
        size_t width = (size_t)argc + 1;
        if (!rn_charge(L, width)) return false;
        Array *row = rn_array(L, width);
        if (!row) return false;
        row->items[row->len++] = a->items[i];
        for (int j = 0; j < argc; ++j) {
            if (!zip_item(L, argv[j], i, &row->items[row->len])) return false;
            row->len++;
        }
        Value value = rn_obj(RN_ARRAY, row);
        if (rows) {
            rows->items[rows->len++] = value;
        } else {
            Value ignored;
            if (!rn_push(L, value)) return false;
            bool ok = rn_call_proc(L, block, 1, &value, &ignored);
            --L->top;
            if (!ok) return false;
        }
    }
    *out = rn_obj(RN_ARRAY, rows);
    return true;
}
