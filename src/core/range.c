#include "sequence.h"
#include "numeric/num.h"
#include "string/str.h"

/* 2 is unordered. Incompatible types do not belong to a range. */
static int range_compare(rn_State *L, Value a, Value b)
{
    if (rn_isnum(a) && rn_isnum(b)) {
        if (a.type == RN_BIGINT && b.type == RN_BIGINT &&
            !rn_charge(L, a.as.big->len)) return 2;
        return num_cmp(a, b);
    }
    if (rn_isstr(a) && a.type == b.type) {
        const String *x = a.as.str, *y = b.as.str;
        size_t n = x->len < y->len ? x->len : y->len;
        if (!rn_charge(L, n)) return 2;
        int cmp = memcmp(x->data, y->data, n);
        return cmp ? (cmp > 0 ? 1 : -1) : (x->len > y->len) - (x->len < y->len);
    }
    return 2;
}

static bool before_end(rn_State *L, Value x, const Range *r)
{
    return r->end.type == RN_NIL || range_compare(L, x, r->end) < (r->exclusive ? 0 : 1);
}

static bool nonempty(rn_State *L, const Range *r)
{
    return r->start.type == RN_NIL || before_end(L, r->start, r);
}

static bool contains_range(rn_State *L, const Range *r, const Range *sub)
{
    if (!nonempty(L, sub)) return false;
    if (r->start.type != RN_NIL && range_compare(L, r->start, sub->start) > 0) return false;
    if (r->end.type == RN_NIL) return true;
    if (!sub->exclusive) return before_end(L, sub->end, r);
    if (range_compare(L, sub->end, r->end) <= 0) return true;

    /* An inclusive 1..3 also covers 1...4. */
    Value last;
    return !r->exclusive && num_is_int(sub->end) &&
           rn_binary(L, OP_SUB, sub->end, rn_int(1), &last) && before_end(L, last, r);
}

static bool range_size(rn_State *L, const Range *r, Value *out)
{
    if (r->start.type == RN_NIL || r->start.type == RN_FLOAT)
        return rn_fail(L, RN_TYPE, "cannot iterate from this range start");
    if (!num_is_int(r->start)) {
        *out = rn_nil();
        return true;
    }
    if (r->end.type == RN_NIL) {
        *out = rn_float(INFINITY);
        return true;
    }
    if (!rn_isnum(r->end)) {
        *out = rn_nil();
        return true;
    }
    if (range_compare(L, r->start, r->end) > 0) {
        *out = rn_int(0);
        return L->status == RN_OK;
    }
    Value end = r->end;
    if (end.type == RN_FLOAT) {
        if (isinf(end.as.f)) {
            *out = end;
            return true;
        }
        double rounded = r->exclusive ? ceil(end.as.f) : floor(end.as.f);
        if (!num_double_int(L, rounded, &end)) return false;
    }
    Value span;
    if (!rn_binary(L, OP_SUB, end, r->start, &span)) return false;
    if (!r->exclusive) return rn_binary(L, OP_ADD, span, rn_int(1), out);
    *out = span;
    return true;
}

/* Sum arithmetic progressions without materializing or visiting elements.
 * Use the checked integer operators throughout, including at INT64_MAX. */
static bool range_sum(rn_State *L, const Range *r, Value initial, Value *out)
{
    Value n, last = r->end, pair, total;
    if (!range_size(L, r, &n)) return false;
    if (n.type == RN_INTEGER && !n.as.i) {
        *out = initial;
        return true;
    }
    if (r->exclusive && !rn_binary(L, OP_SUB, last, rn_int(1), &last)) return false;
    return rn_binary(L, OP_ADD, r->start, last, &pair) &&
           rn_binary(L, OP_MUL, pair, n, &total) &&
           rn_binary(L, OP_DIV, total, rn_int(2), &total) &&
           rn_binary(L, OP_ADD, initial, total, out);
}

static bool range_bsearch(rn_State *L, const Range *r, Value block, Value *out)
{
    if (r->start.type != RN_INTEGER || r->end.type != RN_INTEGER)
        return rn_fail(L, RN_TYPE, "bsearch requires finite 64-bit integer endpoints");
    if (block.type == RN_NIL) return rn_fail(L, RN_RUNTIME, "bsearch requires a block");
    int64_t lo = r->start.as.i, hi = r->end.as.i;
    *out = rn_nil();
    if (lo > hi || (r->exclusive && lo == hi)) return true;
    if (r->exclusive) --hi;
    while (lo <= hi) {
        /* Half of the unsigned distance fits even across the full int64 range. */
        int64_t mid = lo + (int64_t)(((uint64_t)hi - (uint64_t)lo) / 2);
        Value x = rn_int(mid), result;
        if (!rn_charge(L, 1) || !rn_call_proc(L, block, 1, &x, &result)) return false;
        bool left;
        if (rn_isnum(result)) {
            int sign = num_cmp(result, rn_int(0));
            if (sign == 0) {
                *out = x;
                return true;
            }
            left = sign < 0;
        } else if (result.type == RN_BOOL || result.type == RN_NIL) {
            left = rn_truthy(result);
            if (left) *out = x;
        } else return rn_fail(L, RN_TYPE, "bsearch expects a number, boolean, or nil");
        if (left) {
            if (mid == lo) break;
            hi = mid - 1;
        } else {
            if (mid == hi) break;
            lo = mid + 1;
        }
    }
    return true;
}

/* A bounded integer range can be far too large to enumerate. */
static bool range_extrema(rn_State *L, const Range *r, bool min, bool max, Value *out)
{
    if (min && r->start.type == RN_NIL)
        return rn_fail(L, RN_RANGE, "beginless range has no minimum");
    if (max && r->end.type == RN_NIL)
        return rn_fail(L, RN_RANGE, "endless range has no maximum");
    Value lo = rn_nil(), hi = rn_nil();
    if (nonempty(L, r)) {
        lo = r->start;
        hi = r->end;
        if (max && r->exclusive) {
            if (!num_is_int(hi)) return rn_fail(L, RN_TYPE, "cannot exclude non-integer end");
            if (lo.type == RN_FLOAT) return rn_fail(L, RN_TYPE, "expected integer start");
            if (!rn_binary(L, OP_SUB, hi, rn_int(1), &hi)) return false;
        }
    }
    if (L->status != RN_OK) return false;
    if (min && max) {
        Array *a = rn_array(L, 2);
        if (!a || !rn_array_push(L, a, lo) || !rn_array_push(L, a, hi)) return false;
        *out = rn_obj(RN_ARRAY, a);
    } else *out = min ? lo : hi;
    return true;
}

/* The successor order may differ from lexical order ("9".."12").
 * Keep just the requested suffix when walking forward for last(n). */
static bool range_string_items(rn_State *L, const Range *r, bool last,
                               uint64_t count, const Value *needle, Value *out)
{
    bool found = false;
    if (needle) {
        if (r->end.type == RN_NIL)
            return rn_fail(L, RN_TYPE, "cannot determine inclusion in an endless range");
        if (needle->type != r->start.type) { *out = rn_bool(false); return true; }
    }
    Array *a = needle ? NULL : rn_array(L, 0);
    if (!needle) {
        if (!a || !rn_push(L, rn_obj(RN_ARRAY, a))) return false;
        if (!count) { *out = rn_obj(RN_ARRAY, a); return true; }
    }
    Array *walk = rn_str_walk(L, r);
    if (!walk || !rn_push(L, rn_obj(RN_ARRAY, walk))) return false;
    size_t pos = 0;
    Value item;
    while (rn_str_advance(L, r, walk, &item)) {
        if (needle) {
            if (!range_compare(L, *needle, item)) { found = true; break; }
            if (L->status != RN_OK) return false;
        } else if (a->len < count) {
            if (!rn_array_push(L, a, item)) return false;
            if (!last && a->len == count) break;
        } else {
            if (!rn_array_set(L, a, (int64_t)pos, item)) return false;
            if (++pos == a->len) pos = 0;
        }
        rn_safepoint(L);
    }
    if (L->status != RN_OK) return false;
    if (pos) {
        if (!rn_charge(L, a->len)) return false;
        Array *ordered = rn_array(L, a->len);
        if (!ordered) return false;
        memcpy(ordered->items, a->items + pos, (a->len - pos) * sizeof(Value));
        memcpy(ordered->items + a->len - pos, a->items, pos * sizeof(Value));
        ordered->len = a->len;
        a = ordered;
    }
    *out = needle ? rn_bool(found) : rn_obj(RN_ARRAY, a);
    return true;
}

/* Compute the first requested index directly, even for huge ranges.
 * Integer operations can promote to a BigInt at either boundary. */
static bool range_slice(rn_State *L, const Range *r, bool last, Value count, Value *out)
{
    if (count.type != RN_INTEGER) return rn_fail(L, RN_TYPE, "expected an Integer count");
    if (count.as.i < 0) return rn_fail(L, RN_ARGUMENT, "negative array size");
    if (r->start.type == RN_STRING && r->end.type == RN_STRING &&
        r->start.as.str->len == 1 && r->end.as.str->len == 1 &&
        (unsigned char)r->start.as.str->data[0] < 128 &&
        (unsigned char)r->end.as.str->data[0] < 128) {
        int start = (unsigned char)r->start.as.str->data[0];
        int end = (unsigned char)r->end.as.str->data[0] + !r->exclusive;
        int size = end > start ? end - start : 0;
        if (count.as.i < size) size = (int)count.as.i;
        if (last) start = end - size;
        if (!rn_charge(L, (uint64_t)size)) return false;
        Array *a = rn_array(L, (size_t)size);
        if (!a) return false;
        for (int i = 0; i < size; i++) {
            unsigned char byte = (unsigned char)(start + i);
            Value x = rn_str(L, (const char *)&byte, 1);
            if (x.type == RN_NIL || !rn_array_push(L, a, x)) return false;
        }
        *out = rn_obj(RN_ARRAY, a);
        return true;
    }
    if (rn_isstr(r->start)) {
        size_t top = L->top;
        bool ok = range_string_items(L, r, last, (uint64_t)count.as.i, NULL, out);
        L->top = top;
        return ok;
    }
    if ((r->start.type != RN_NIL && !num_is_int(r->start)) ||
        (r->end.type != RN_NIL && !num_is_int(r->end)))
        return rn_fail(L, RN_TYPE, "expected integer range");
    Value x = r->start;
    if (last) {
        Value offset = rn_int(count.as.i - (r->exclusive ? 0 : 1));
        if (!rn_binary(L, OP_SUB, r->end, offset, &x)) return false;
        if (r->start.type != RN_NIL && range_compare(L, x, r->start) < 0) x = r->start;
        if (L->status != RN_OK) return false;
    }
    Array *a = rn_array(L, 0);
    if (!a) return false;
    for (int64_t i = 0; i < count.as.i && before_end(L, x, r); ++i) {
        if (!rn_charge(L, 1) || !rn_array_push(L, a, x)) return false;
        if (i + 1 < count.as.i && !rn_binary(L, OP_ADD, x, rn_int(1), &x)) return false;
    }
    *out = rn_obj(RN_ARRAY, a);
    return L->status == RN_OK;
}

bool rn_core_range(RN_METHOD_ARGS)
{
    if (recv.type != RN_RANGE_VALUE) return false;
    const Range *r = recv.as.range;
    bool first = rn_name_is(name, "first");
    bool cover = rn_name_is(name, "cover?");
    bool overlap = rn_name_is(name, "overlap?");
    bool member = rn_name_is(name, "include?") || rn_name_is(name, "member?");
    if (block.type == RN_NIL && rn_name_is(name, "sum") && num_is_int(r->start) &&
        num_is_int(r->end) && (!argc || (argc == 1 && num_is_int(argv[0]))))
        return range_sum(L, r, argc ? argv[0] : rn_int(0), out);
    /* A sorted integer range can answer counted extrema in O(k), including
     * min(k) on an endless range and max(k) on a beginless range. */
    if (argc == 1 && block.type == RN_NIL &&
        (rn_name_is(name, "min") || rn_name_is(name, "max")) &&
        (num_is_int(r->start) || r->start.type == RN_NIL) &&
        (num_is_int(r->end) || r->end.type == RN_NIL)) {
        bool max = rn_name_is(name, "max");
        if ((max ? r->end : r->start).type == RN_NIL)
            return rn_fail(L, RN_RANGE, "range has no requested endpoint");
        int64_t count;
        if (!rn_str_as_long(L, argv[0], &count) ||
            !range_slice(L, r, max, rn_int(count), out)) return false;
        if (max) {
            Array *a = out->as.array;
            for (size_t i = 0; i < a->len / 2; ++i) {
                Value tmp = a->items[i];
                a->items[i] = a->items[a->len - i - 1];
                a->items[a->len - i - 1] = tmp;
            }
        }
        return true;
    }
    if (!argc && block.type == RN_NIL) {
        if (rn_name_is(name, "count")) {
            if (r->start.type == RN_NIL || r->end.type == RN_NIL) {
                *out = rn_float(INFINITY);
                return true;
            }
            if (rn_isnum(r->start) && rn_isnum(r->end)) return range_size(L, r, out);
        }
        bool both = rn_name_is(name, "minmax");
        bool min = both || rn_name_is(name, "min");
        bool max = both || rn_name_is(name, "max");
        if ((min || max) && (rn_isnum(r->start) || r->start.type == RN_NIL) &&
            (rn_isnum(r->end) || r->end.type == RN_NIL))
            return range_extrema(L, r, min, max, out);
    }
    if (first || rn_name_is(name, "last")) {
        if (argc > 1) goto arity;
        Value endpoint = first ? r->start : r->end;
        if (endpoint.type == RN_NIL)
            return rn_fail(L, RN_RANGE, "range has no %s element", first ? "first" : "last");
        if (argc) return range_slice(L, r, !first, argv[0], out);
        *out = endpoint;
    } else if (cover || overlap || member || rn_name_is(name, "===")) {
        if (argc != 1) goto arity;
        Value x = argv[0];
        bool yes;
        if (overlap) {
            if (x.type != RN_RANGE_VALUE) return rn_fail(L, RN_TYPE, "expected Range");
            const Range *s = x.as.range;
            yes = nonempty(L, r) && nonempty(L, s) &&
                  (s->start.type == RN_NIL || before_end(L, s->start, r)) &&
                  (r->start.type == RN_NIL || before_end(L, r->start, s));
        } else if (cover && x.type == RN_RANGE_VALUE) {
            yes = contains_range(L, r, x.as.range);
        } else if (member && rn_isstr(r->start)) {
            size_t top = L->top;
            bool ok = range_string_items(L, r, false, 0, &x, out);
            L->top = top;
            return ok;
        } else {
            yes = (r->start.type == RN_NIL || range_compare(L, r->start, x) <= 0)
                  && before_end(L, x, r);
        }
        *out = rn_bool(yes);
    } else if (rn_name_is(name, "bsearch")) {
        if (argc) goto arity;
        return range_bsearch(L, r, block, out);
    } else if (rn_name_is(name, "step")) {
        if (argc > 1) goto arity;
        Value by = argc ? argv[0] : rn_int(1);
        *out = recv;
        if (block.type == RN_NIL) return rn_core_step_enum(L, r->start, r->end, by, r->exclusive, out);
        return rn_core_steps(L, block, r->start, r->end, by, r->exclusive);
    } else {
        if (rn_name_is(name, "begin")) *out = r->start;
        else if (rn_name_is(name, "end")) *out = r->end;
        else if (rn_name_is(name, "exclude_end?")) *out = rn_bool(r->exclusive);
        else if (rn_name_is(name, "size")) {
            if (argc) goto arity;
            return range_size(L, r, out);
        } else return false;
        if (argc) goto arity;
    }
    return L->status == RN_OK;
arity:
    return rn_fail(L, RN_ARGUMENT, "wrong number of arguments for Range method");
}
