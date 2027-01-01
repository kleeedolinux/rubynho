#include "local.h"

bool col_as_index(rn_State *L, Value v, int64_t *index)
{
    if (v.type == RN_INTEGER) *index = v.as.i;
    else if (v.type == RN_FLOAT && v.as.f >= -0x1p63 && v.as.f < 0x1p63)
        *index = (int64_t)v.as.f;
    else {
        if (rn_isnum(v)) rn_fail(L, RN_RANGE, "array index out of range");
        else rn_fail(L, RN_TYPE, "expected an Integer");
        return false;
    }
    return true;
}

/* An inclusive INT64_MAX endpoint can produce INT64_MAX+1 elements
 * before slicing clips the length to the array. */
static bool span(rn_State *L, const Array *a, const Range *r, int64_t *start, uint64_t *count)
{
    int64_t lo = 0, hi = (int64_t)a->len;
    if (r->start.type != RN_NIL && !col_as_index(L, r->start, &lo)) return false;
    if (r->end.type != RN_NIL && !col_as_index(L, r->end, &hi)) return false;
    if (lo < 0) lo += (int64_t)a->len;
    if (hi < 0) hi += (int64_t)a->len;
    *start = lo;
    *count = lo < 0 || hi < lo ? 0 :
        (uint64_t)(hi - lo) + (!r->exclusive && r->end.type != RN_NIL);
    return true;
}

static bool copy_slice(rn_State *L, const Array *a, size_t pos, size_t n, Value *out)
{
    if (!rn_charge(L, n)) return false;
    Array *result = rn_array_copy(L, n ? a->items + pos : NULL, n);
    if (!result) return false;
    *out = rn_obj(RN_ARRAY, result);
    return true;
}

static bool values_at(rn_State *L, const Array *a, int argc, const Value *argv, Value *out)
{
    if (!rn_charge(L, (uint64_t)argc)) return false;
    Array *result = rn_array(L, (size_t)argc);
    if (!result) return false;
    for (int i = 0; i < argc; i++) {
        int64_t index;
        if (argv[i].type != RN_RANGE_VALUE) {
            if (!col_as_index(L, argv[i], &index) ||
                !rn_array_push(L, result, rn_array_get(a, index))) return false;
            continue;
        }
        uint64_t n;
        if (!span(L, a, argv[i].as.range, &index, &n)) return false;
        if (index < 0) return rn_fail(L, RN_RANGE, "range starts before array");
        if (n > SIZE_MAX / sizeof(Value) - result->len)
            return rn_fail(L, RN_RANGE, "array too large");
        size_t end = result->len + (size_t)n;
        if (!rn_charge(L, n) || !col_reserve(L, result, end)) return false;
        uint64_t pos = (uint64_t)index;
        while (result->len < end) {
            result->items[result->len++] = pos < a->len ? a->items[pos] : rn_nil();
            pos++;
        }
    }
    *out = rn_obj(RN_ARRAY, result);
    return true;
}

/* Move the tail first. For a self-splice the replacement is the entire
 * original array, so its tail destination lies beyond the original items. */
static bool splice(rn_State *L, Array *a, size_t pos, size_t remove,
                   const Value *items, size_t insert, bool self)
{
    size_t tail = pos < a->len ? a->len - pos - remove : 0;
    size_t gap = pos > a->len ? pos - a->len : 0;
    if (insert > SIZE_MAX / sizeof(Value) - pos - tail)
        return rn_fail(L, RN_RANGE, "array too large");
    size_t length = pos + insert + tail;
    if (!rn_charge(L, gap + insert + tail) || !col_reserve(L, a, length)) return false;
    rn_gc_before_bulk(L, &a->obj);
    if (tail && insert != remove)
        memmove(a->items + pos + insert, a->items + pos + remove, tail * sizeof(Value));
    for (size_t i = a->len; i < pos; ++i) a->items[i] = rn_nil();
    if (insert)
        memmove(a->items + pos, self ? a->items : items, insert * sizeof(Value));
    a->len = length;
    return true;
}

static bool slice(rn_State *L, Array *a, int keys, const Value *argv,
                  bool set, bool cut, Value *out)
{
    if (keys < 1 || keys > 2) return rn_fail(L, RN_ARGUMENT, "wrong number of array arguments");
    bool single = keys == 1 && argv[0].type != RN_RANGE_VALUE;
    uint64_t count = 1;
    int64_t index;
    *out = rn_nil();
    if (!single && keys == 1) {
        if (!span(L, a, argv[0].as.range, &index, &count)) return false;
    } else {
        if (!col_as_index(L, argv[0], &index)) return false;
        if (single && set) {
            *out = argv[1];
            return rn_array_set(L, a, index, argv[1]);
        }
        if (index < 0) index += (int64_t)a->len;
        if (!single) {
            int64_t length;
            if (!col_as_index(L, argv[1], &length)) return false;
            if (length < 0) return !set || rn_fail(L, RN_INDEX, "negative slice length");
            count = (uint64_t)length;
        }
    }
    if (index < 0) return !set || rn_fail(L, RN_RANGE, "array index too small");
    if (!set && (uint64_t)index > a->len) return true;
    if ((uint64_t)index > SIZE_MAX / sizeof(Value))
        return rn_fail(L, RN_RANGE, "array index too large");
    size_t pos = (size_t)index;
    size_t available = pos < a->len ? a->len - pos : 0;
    size_t n = count < available ? (size_t)count : available;
    if (set) {
        *out = argv[keys];
        const Array *src = out->type == RN_ARRAY ? out->as.array : NULL;
        return splice(L, a, pos, n, src ? src->items : out, src ? src->len : 1, src == a);
    }
    if (single) *out = n ? a->items[pos] : rn_nil();
    else if (!copy_slice(L, a, pos, n, out)) return false;
    if (cut && n) {
        size_t tail = available - n;
        if (!rn_charge(L, tail)) return false;
        rn_gc_before_bulk(L, &a->obj);
        if (tail) memmove(a->items + pos, a->items + pos + n, tail * sizeof(Value));
        a->len -= n;
    }
    return true;
}

/* Ruby extends the array before yielding. A break or raised exception
 * leaves the tail initialized to nil. Never retain a pointer across a
 * callback, since it can resize, replace or clear the receiver. */
static bool fill_array(rn_State *L, Array *a, int argc, const Value *argv, Value block)
{
    bool yield = block.type != RN_NIL;
    if (!yield && !argc) return rn_fail(L, RN_ARGUMENT, "missing fill value");
    Value value = yield ? rn_nil() : *argv++;
    if (!yield) --argc;
    if (argc > 2) return rn_fail(L, RN_ARGUMENT, "too many fill arguments");

    int64_t start = 0;
    uint64_t count;
    if (argc == 1 && argv[0].type == RN_RANGE_VALUE) {
        if (!span(L, a, argv[0].as.range, &start, &count)) return false;
        if (start < 0) return rn_fail(L, RN_RANGE, "range starts before array");
    } else {
        if (argc && argv[0].type != RN_NIL && !col_as_index(L, argv[0], &start))
            return false;
        if (start < 0) start += (int64_t)a->len;
        if (start < 0) start = 0;
        int64_t length = (int64_t)a->len - start;
        if (argc == 2 && argv[1].type != RN_NIL && !col_as_index(L, argv[1], &length))
            return false;
        if (length < 0) return true;
        count = (uint64_t)length;
    }
    if ((uint64_t)start > SIZE_MAX / sizeof(Value) ||
        count > SIZE_MAX / sizeof(Value) - (size_t)start)
        return rn_fail(L, RN_RANGE, "array too large");
    size_t pos = (size_t)start, end = pos + (size_t)count;
    size_t gap = pos > a->len ? pos - a->len : 0;
    if (!rn_charge(L, gap + count) || !col_reserve(L, a, end)) return false;
    size_t extend = yield ? end : pos;
    while (a->len < extend) a->items[a->len++] = rn_nil();
    if (yield) {
        for (size_t i = pos; i < end; ++i) {
            Value arg = rn_int((int64_t)i);
            if (!rn_call_proc(L, block, 1, &arg, &value)) return false;
            if (i >= a->len) break;
            rn_gc_preserve(L, a->items[i]);
            a->items[i] = value;
        }
    } else {
        for (size_t i = pos; i < end; ++i) {
            if (i < a->len) rn_gc_preserve(L, a->items[i]);
            a->items[i] = value;
        }
        if (end > a->len) a->len = end;
    }
    return true;
}

bool col_index(RN_METHOD_ARGS)
{
    Array *a = recv.as.array;
    int64_t index;
    bool get = rn_name_is(name, "[]") || rn_name_is(name, "slice");
    if ((get && argc == 1 && argv[0].type != RN_RANGE_VALUE) || rn_name_is(name, "at")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        if (!col_as_index(L, argv[0], &index)) return false;
        *out = rn_array_get(a, index);
        return true;
    }
    bool set = rn_name_is(name, "[]=");
    bool cut = rn_name_is(name, "slice!");
    if (get || set || cut) return slice(L, a, argc - (set ? 1 : 0), argv, set, cut, out);
    if (rn_name_is(name, "fill")) {
        if (!fill_array(L, a, argc, argv, block)) return false;
        *out = recv;
        return true;
    }
    if (rn_name_is(name, "insert")) {
        if (!argc) return rn_fail(L, RN_ARGUMENT, "expected an index");
        if (!col_as_index(L, argv[0], &index)) return false;
        *out = recv;
        if (argc == 1) return true;
        if (index < 0) index += (int64_t)a->len + 1;
        if (index < 0) return rn_fail(L, RN_INDEX, "index before start of array");
        if ((uint64_t)index > SIZE_MAX / sizeof(Value))
            return rn_fail(L, RN_RANGE, "array index too large");
        return splice(L, a, (size_t)index, 0, argv + 1, (size_t)argc - 1, false);
    }
    if (rn_name_is(name, "fetch")) {
        if (argc < 1 || argc > 2) return rn_fail(L, RN_ARGUMENT, "expected one or two arguments");
        if (!col_as_index(L, argv[0], &index)) return false;
        if (index < 0) index += (int64_t)a->len;
        if (index >= 0 && (uint64_t)index < a->len) *out = a->items[index];
        else if (block.type != RN_NIL) return rn_call_proc(L, block, 1, argv, out);
        else if (argc == 2) *out = argv[1];
        else return rn_fail(L, RN_INDEX, "array index out of bounds");
        return true;
    }
    if (rn_name_is(name, "values_at")) return values_at(L, a, argc, argv, out);
    bool last = rn_name_is(name, "last");
    if (last || rn_name_is(name, "first")) {
        if (!argc) {
            *out = rn_array_get(a, last ? -1 : 0);
            return true;
        }
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected zero or one argument");
        if (!col_as_index(L, argv[0], &index)) return false;
        if (index < 0) return rn_fail(L, RN_ARGUMENT, "negative array size");
        size_t n = (uint64_t)index < a->len ? (size_t)index : a->len;
        return copy_slice(L, a, last ? a->len - n : 0, n, out);
    }
    return false;
}
