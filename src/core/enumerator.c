#include "sequence.h"
#include "numeric/num.h"
#include <float.h>

bool rn_seq_prepare(rn_State *L, Cursor *c)
{
    if (c->receiver.type != RN_RANGE_VALUE || c->walk) return true;
    const Range *r = c->receiver.as.range;
    if (!rn_isstr(r->start)) return true;
    c->walk = rn_str_walk(L, r);
    if (!c->walk) return false;
    if (c->reverse) {
        if (r->end.type == RN_NIL) return rn_fail(L, RN_RANGE, "cannot reverse an endless range");
        Array *all = rn_array(L, 0);
        if (!all) return false;
        Value item;
        while (rn_str_advance(L, r, c->walk, &item))
            if (!rn_array_push(L, all, item)) return false;
        if (L->status != RN_OK) return false;
        c->walk->items[WALK_WINDOW] = rn_obj(RN_ARRAY, all);
    }
    return true;
}

static bool advance_range(rn_State *L, Cursor *c, Value *item)
{
    const Range *r = c->receiver.as.range;
    if (c->walk) {
        if (!c->reverse) return rn_str_advance(L, r, c->walk, item);
        Array *all = c->walk->items[WALK_WINDOW].as.array;
        if (c->index >= all->len) return false;
        *item = all->items[all->len - c->index - 1];
        return true;
    }
    if (c->stride.type != RN_NIL) {
        if (c->reverse) return rn_fail(L, RN_RANGE, "cannot reverse a stepped range");
        int sign = num_cmp(c->stride, rn_int(0));
        if (c->stride.type == RN_FLOAT || r->start.type == RN_FLOAT) {
            double first = num_double(r->start), step = num_double(c->stride);
            double last = r->end.type == RN_NIL ? copysign(INFINITY, step) : num_double(r->end);
            if (isnan(first) || isnan(last))
                return rn_fail(L, RN_ARGUMENT, "NaN in numeric step");
            if (sign > 0 ? first > last : first < last) return false;
            if (c->index && (first == last || isinf(step))) return false;
            double v = c->index ? first + (double)c->index * step : first;
            if (isinf(v) && isfinite(first)) v = fma((double)c->index, step, first);
            if (sign > 0 ? v >= last : v <= last) {
                double err = (fabs(first) + fabs(last) + fabs(last-first)) / fabs(step);
                double n = (last - first) / step;
                if (r->exclusive || (double)c->index > n + fmin(err*DBL_EPSILON, 0.5))
                    return false;
                v = last;
            }
            *item = rn_float(v);
            return true;
        }
        if (!c->index) *item = r->start;
        else if (!rn_binary(L, OP_MUL, rn_int((int64_t)c->index), c->stride, item) ||
                 !rn_binary(L, OP_ADD, r->start, *item, item)) return false;
        if (r->end.type == RN_NIL) return true;
        if (item->type == RN_BIGINT && r->end.type == RN_BIGINT &&
            !rn_charge(L, r->end.as.big->len)) return false;
        int cmp = num_cmp(*item, r->end);
        return cmp == -sign || (!cmp && !r->exclusive);
    }
    if (!num_is_int(r->start) || (r->end.type != RN_NIL && !rn_isnum(r->end)))
        return rn_fail(L, RN_TYPE, "expected a discrete range");
    if (c->reverse && !num_is_int(r->end))
        return rn_fail(L, RN_RANGE, "expected a finite integer endpoint");
    *item = c->reverse ? r->end : r->start;
    if (c->reverse && r->exclusive && !rn_binary(L, OP_SUB, *item, rn_int(1), item))
        return false;
    if (c->index && !rn_binary(L, c->reverse ? OP_SUB : OP_ADD,
                               *item, rn_int((int64_t)c->index), item)) return false;
    Value limit = c->reverse ? r->start : r->end;
    if (limit.type == RN_BIGINT && item->type == RN_BIGINT &&
        !rn_charge(L, limit.as.big->len)) return false;
    if (c->reverse) return num_cmp(*item, r->start) >= 0;
    return r->end.type == RN_NIL || num_cmp(*item, r->end) < (r->exclusive ? 0 : 1);
}

static bool seq_raw(rn_State *L, Cursor *c, Value *item)
{
    if (c->index >= INT64_MAX) return rn_fail(L, RN_LIMIT, "iteration limit exceeded");
    Value seq = c->receiver;
    if (seq.type == RN_RANGE_VALUE) {
        if (!advance_range(L, c, item)) return false;
    } else {
        size_t count = seq.type == RN_ARRAY ? seq.as.array->len : seq.as.hash->len;
        if (c->reverse && c->index > count) c->index = count;
        if (c->reverse ? c->index == 0 : c->index >= count) return false;
        size_t i = c->reverse ? --c->index : c->index;
        if (seq.type == RN_ARRAY) {
            *item = c->mode == EACH_INDEX ? rn_int((int64_t)i) : seq.as.array->items[i];
        } else {
            Entry entry = seq.as.hash->entries[i];
            if (c->mode == EACH_KEY) *item = entry.key;
            else if (c->mode == EACH_VALUE) *item = entry.value;
            else {
                Array *p = rn_array(L, 2);
                if (!p || !rn_array_push(L, p, entry.key) || !rn_array_push(L, p, entry.value))
                    return false;
                *item = rn_obj(RN_ARRAY, p);
            }
        }
    }
    if (!c->reverse || seq.type == RN_RANGE_VALUE) ++c->index;
    return rn_charge(L, 1);
}

/* Derive each projected item from the logical index. Only a single window
 * is materialized, even when taking a few rows from a huge stepped range. */
bool rn_seq_advance(rn_State *L, Cursor *c, Value *item)
{
    if (c->mode != SLICE && c->mode != CONS && c->mode != WITH_INDEX)
        return seq_raw(L, c, item);
    if (c->reverse) return rn_fail(L, RN_RANGE, "cannot reverse a projected sequence");
    if (c->index >= INT64_MAX) return rn_fail(L, RN_LIMIT, "iteration limit exceeded");
    Cursor raw = *c;
    raw.mode = EACH;
    bool indexed = c->mode == WITH_INDEX;
    if (!indexed && (c->parameter.type != RN_INTEGER || c->parameter.as.i <= 0))
        return rn_fail(L, RN_ARGUMENT, "window must be positive");
    uint64_t width = indexed ? 1u : (uint64_t)c->parameter.as.i;
    if (c->mode == SLICE) {
        if (width > SIZE_MAX || raw.index > SIZE_MAX / width)
            return rn_fail(L, RN_LIMIT, "slice index too large");
        raw.index *= (size_t)width;
    }
    Value value;
    if (!seq_raw(L, &raw, &value)) return false;
    /* A string successor cannot be sought by ordinal. Keep the overlap
     * outside the yielded array so block edits cannot resize the cursor. */
    bool rolling = c->mode == CONS && c->walk;
    Value overlap = rolling ? c->walk->items[WALK_WINDOW] : rn_nil();
    Array *a = overlap.type == RN_ARRAY
             ? rn_array_copy(L, overlap.as.array->items, overlap.as.array->len)
             : rn_array(L, indexed ? 2 : 1);
    if (!a || !rn_array_push(L, a, value)) return false;
    while (a->len < width && seq_raw(L, &raw, &value))
        if (!rn_array_push(L, a, value)) return false;
    if (L->status != RN_OK || (c->mode == CONS && a->len < width)) return false;
    if (rolling && width > 1) {
        if (!rn_charge(L, width)) return false;
        Array *tail = rn_array_copy(L, a->items + 1, a->len - 1);
        if (!tail || !rn_array_set(L, c->walk, WALK_WINDOW, rn_obj(RN_ARRAY, tail))) return false;
    }
    if (indexed) {
        Value index;
        if (!rn_binary(L, OP_ADD, c->parameter, rn_int((int64_t)c->index), &index) ||
            !rn_array_push(L, a, index)) return false;
    }
    *item = rn_obj(RN_ARRAY, a);
    ++c->index;
    return true;
}

/* An enumerator owns its source and a separate cursor for external iteration.
 * Internal calls such as map always start at the beginning. */
bool rn_seq_new(rn_State *L, Value source, Value stride, Action mode, Value *out)
{
    Enumerator *e = rn_alloc_obj(L, RN_OBJECT, sizeof(*e));
    if (!e) return false;
    e->instance.klass = L->enumerator_class;
    e->source = source;
    e->stride = stride;
    e->method = (uint8_t)mode;
    *out = rn_obj(RN_OBJECT, e);
    return true;
}

bool rn_core_step_enum(rn_State *L, Value first, Value end, Value by, bool exclusive, Value *out)
{
    if (!rn_isnum(first) || !rn_isnum(by) || (end.type != RN_NIL && !rn_isnum(end)))
        return rn_fail(L, RN_TYPE, "numeric step arguments required");
    int sign = num_cmp(by, rn_int(0));
    if (!sign || sign == 2) return rn_fail(L, RN_ARGUMENT, "step cannot be zero or NaN");
    Range *r = rn_alloc_obj(L, RN_RANGE_VALUE, sizeof(*r));
    if (!r) return false;
    r->start = first;
    r->end = end;
    r->exclusive = exclusive;
    return rn_seq_new(L, rn_obj(RN_RANGE_VALUE, r), by, EACH, out);
}

static bool enum_size(rn_State *L, Cursor c, String *name, Value *out)
{
    Value source = c.receiver;
    if (source.type == RN_ARRAY) *out = rn_int((int64_t)source.as.array->len);
    else if (source.type == RN_HASH) *out = rn_int((int64_t)source.as.hash->len);
    else if (c.stride.type == RN_NIL)
        return rn_core_range(L, source, name, 0, NULL, rn_nil(), out);
    else {
        Range *r = source.as.range;
        if (r->end.type == RN_NIL) *out = rn_float(INFINITY);
        else if (num_is_int(r->start) && num_is_int(r->end) && num_is_int(c.stride)) {
            Value span;
            int sign = num_cmp(c.stride, rn_int(0));
            if (!rn_binary(L, OP_SUB, r->end, r->start, &span)) return false;
            if (r->exclusive && !rn_binary(L, OP_SUB, span, rn_int(sign), &span)) return false;
            if (num_cmp(span, rn_int(0)) == -sign) *out = rn_int(0);
            else if (!rn_binary(L, OP_DIV, span, c.stride, out) ||
                     !rn_binary(L, OP_ADD, *out, rn_int(1), out)) return false;
        } else *out = rn_nil();
    }
    return true;
}

static bool exhausted(rn_State *L)
{
    const char *message = "iteration reached an end";
    String *name = rn_string(L, "StopIteration", 13);
    if (!name) return false;
    Value klass = rn_table_get(L->constants, name);
    if (klass.type == RN_CLASS) {
        Instance *obj = rn_alloc_obj(L, RN_OBJECT, sizeof(*obj));
        if (!obj) return false;
        obj->klass = klass.as.klass;
        String *key = rn_string(L, "@message", 8);
        Value text = rn_str(L, message, strlen(message));
        L->pending_exception = rn_obj(RN_OBJECT, obj);
        if (!key || text.type != RN_STRING ||
            !rn_set_ivar(L, L->pending_exception, key, text)) return false;
    }
    return rn_fail(L, RN_INDEX, "%s", message);
}

bool rn_seq_method(RN_METHOD_ARGS, Cursor c)
{
    (void)argv;
    (void)block;
    bool next = rn_name_is(name, "next"), size = rn_name_is(name, "size");
    bool rewind = rn_name_is(name, "rewind");
    if (!next && !size && !rewind && !rn_name_is(name, "peek")) return false;
    if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
    Enumerator *e = (Enumerator *)recv.as.instance;
    if (size) {
        if (!enum_size(L, c, name, out)) return false;
        if ((c.mode != SLICE && c.mode != CONS) || !num_is_int(*out)) return true;
        Value extra = rn_int(c.parameter.as.i - 1);
        if (c.mode == SLICE)
            return rn_binary(L, OP_ADD, *out, extra, out) &&
                   rn_binary(L, OP_DIV, *out, c.parameter, out);
        if (!rn_binary(L, OP_SUB, *out, extra, out)) return false;
        if (num_cmp(*out, rn_int(0)) < 0) *out = rn_int(0);
        return true;
    }
    if (rewind) {
        e->index = 0;
        rn_gc_preserve(L, rn_obj(RN_ARRAY, e->walk));
        e->walk = NULL;
        *out = recv;
        return true;
    }
    c.index = e->index;
    c.walk = e->walk;
    if (!rn_seq_prepare(L, &c)) return false;
    if (c.walk) {
        if (e->walk != c.walk) {
            rn_gc_preserve(L, rn_obj(RN_ARRAY, e->walk));
            e->walk = c.walk;
        }
        Value peek = c.walk->items[WALK_PEEK];
        if (peek.type != RN_NIL) {
            *out = peek;
            if (next) {
                ++e->index;
                return rn_array_set(L, c.walk, WALK_PEEK, rn_nil());
            }
            return true;
        }
    }
    Value item;
    if (!rn_seq_advance(L, &c, &item)) return L->status == RN_OK && exhausted(L);
    if (next) e->index = c.index;
    else if (c.walk && !rn_array_set(L, c.walk, WALK_PEEK, item)) return false;
    *out = item;
    return true;
}
