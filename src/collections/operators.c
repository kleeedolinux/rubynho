#include "local.h"
#include "string/str.h"

typedef struct JoinPath {
    const Array *array;
    const struct JoinPath *parent;
} JoinPath;

/* Stream common scalar values straight into the result. A temporary String
 * per integer would otherwise remain live until the next GC safe point. */
static bool join_item(rn_State *L, StrBuf *buf, Value item)
{
    if (item.type == RN_NIL) return true;
    if (item.type == RN_BOOL)
        return item.as.boolean ? sb_add(L, buf, "true", 4) : sb_add(L, buf, "false", 5);
    if (item.type == RN_INTEGER) {
        char digits[20];
        size_t pos = sizeof digits;
        int64_t n = item.as.i;
        uint64_t magnitude = n < 0 ? (uint64_t)(-(n + 1)) + 1 : (uint64_t)n;
        do {
            digits[--pos] = (char)('0' + magnitude % 10);
            magnitude /= 10;
        } while (magnitude);
        if (n < 0) digits[--pos] = '-';
        return sb_add(L, buf, digits + pos, sizeof digits - pos);
    }
    const String *s = rn_isstr(item) ? item.as.str : rn_format(L, item, false);
    return s && sb_add(L, buf, s->data, s->len);
}

static bool join_into(rn_State *L, const Array *a, const String *sep,
                      StrBuf *buf, const JoinPath *parent)
{
    unsigned depth = 0;
    for (const JoinPath *p = parent; p; p = p->parent) {
        if (p->array == a)
            return rn_fail(L, RN_ARGUMENT, "recursive array join");
        if (++depth == RN_MAX_DEPTH)
            return rn_fail(L, RN_LIMIT, "array join depth exceeded");
    }
    JoinPath here = {a, parent};
    if (!rn_charge(L, a->len)) return false;
    for (size_t i = 0; i < a->len; ++i) {
        if (i && sep && !sb_add(L, buf, sep->data, sep->len)) return false;
        Value item = a->items[i];
        if (item.type == RN_ARRAY) {
            if (!join_into(L, item.as.array, sep, buf, &here)) return false;
        } else if (!join_item(L, buf, item)) return false;
    }
    return true;
}

static bool join(rn_State *L, Array *a, Value sep, Value *out)
{
    if (sep.type != RN_NIL && sep.type != RN_STRING)
        return rn_fail(L, RN_TYPE, "expected a String separator");
    StrBuf buf = {0};
    if (!join_into(L, a, sep.type == RN_STRING ? sep.as.str : NULL, &buf, NULL)) {
        sb_free(L, &buf);
        return false;
    }
    return sb_finish(L, &buf, out);
}

static bool repeat(rn_State *L, const Array *a, Value n, Value *out)
{
    int64_t count;
    if (!col_as_index(L, n, &count)) return false;
    if (count < 0) return rn_fail(L, RN_ARGUMENT, "negative repetition count");
    if (a->len && (uint64_t)count > SIZE_MAX / sizeof(Value) / a->len)
        return rn_fail(L, RN_RANGE, "array too large");
    size_t len = a->len * (size_t)count;
    if (!rn_charge(L, len)) return false;
    Array *result = rn_array(L, len);
    if (!result) return false;
    if (len) {
        memcpy(result->items, a->items, a->len * sizeof(Value));
        for (size_t i = a->len; i < len; ) {
            size_t ncopy = i < len - i ? i : len - i;
            memcpy(result->items + i, result->items, ncopy * sizeof(Value));
            i += ncopy;
        }
    }
    result->len = len;
    *out = rn_obj(RN_ARRAY, result);
    return true;
}

static bool plus(rn_State *L, const Array *a, const Array *b, Value *out)
{
    if (b->len > SIZE_MAX / sizeof(Value) - a->len)
        return rn_fail(L, RN_RANGE, "array too large");
    size_t len = a->len + b->len;
    if (!rn_charge(L, len)) return false;
    Array *result = rn_array(L, len);
    if (!result) return false;
    if (len) {
        if (a->len) memcpy(result->items, a->items, a->len * sizeof(Value));
        if (b->len) memcpy(result->items + a->len, b->items, b->len * sizeof(Value));
    }
    result->len = len;
    *out = rn_obj(RN_ARRAY, result);
    return true;
}

enum SetOp { UNION, DIFFERENCE, INTERSECTION, INTERSECT_P };

static bool sets(rn_State *L, enum SetOp op, const Array *a,
                 int argc, const Value *argv, Value *out)
{
    if (!rn_charge(L, a->len + (size_t)argc)) return false;
    for (int k = 0; k < argc; ++k) {
        if (argv[k].type != RN_ARRAY) return rn_fail(L, RN_TYPE, "expected an Array");
        if (!rn_charge(L, argv[k].as.array->len)) return false;
    }
    Hash *seen = rn_hash(L);
    if (!seen) return false;
    if (op == UNION) {
        /* Dense hash entries retain insertion order, including nil keys. */
        for (int k = -1; k < argc; ++k) {
            const Array *src = k < 0 ? a : argv[k].as.array;
            for (size_t i = 0; i < src->len; ++i) {
                Value item = src->items[i];
                size_t index;
                if (!col_lookup(L, seen, item, &index)) return false;
                if (index == SIZE_MAX && !rn_hash_set(L, seen, item, item)) return false;
            }
        }
        size_t count = seen->len;
        Array *result = rn_array(L, count);
        if (!result) return false;
        for (size_t i = 0; i < count; ++i)
            result->items[result->len++] = seen->entries[i].value;
        *out = rn_obj(RN_ARRAY, result);
        return true;
    }
    for (int k = 0; k < argc; ++k) {
        const Array *src = argv[k].as.array;
        for (size_t i = 0; i < src->len; ++i) {
            Value key = src->items[i];
            /* Advance each intersection candidate at most once per operand. */
            if (op == INTERSECTION && k) {
                Value tag;
                if (!col_get(L, seen, key, &tag)) return false;
                if (tag.type != RN_INTEGER || tag.as.i != k) continue;
            }
            if (!rn_hash_set(L, seen, key, rn_int(k + 1))) return false;
        }
    }
    Array *result = op == INTERSECT_P ? NULL : rn_array(L, 0);
    if (!result && op != INTERSECT_P) return false;
    for (size_t i = 0; i < a->len; ++i) {
        Value key = a->items[i], tag;
        if (!col_get(L, seen, key, &tag)) return false;
        if (op == INTERSECT_P) {
            if (tag.type == RN_NIL) continue;
            *out = rn_bool(true);
            return true;
        }
        if (op == DIFFERENCE && tag.type != RN_NIL) continue;
        if (op == INTERSECTION && argc) {
            if (tag.type != RN_INTEGER || tag.as.i != argc) continue;
            if (!rn_hash_set(L, seen, key, rn_nil())) return false;
        }
        if (!rn_array_push(L, result, key)) return false;
    }
    *out = result ? rn_obj(RN_ARRAY, result) : rn_bool(false);
    return true;
}

bool col_operators(RN_METHOD_ARGS)
{
    (void)block;
    Array *a = recv.as.array;
    if (rn_name_is(name, "join")) {
        if (argc > 1) return rn_fail(L, RN_ARGUMENT, "expected zero or one argument");
        return join(L, a, argc ? argv[0] : rn_nil(), out);
    }
    if (rn_name_is(name, "union")) return sets(L, UNION, a, argc, argv, out);
    if (rn_name_is(name, "difference")) return sets(L, DIFFERENCE, a, argc, argv, out);
    if (rn_name_is(name, "intersection")) return sets(L, INTERSECTION, a, argc, argv, out);
    bool query = rn_name_is(name, "intersect?");
    if (!query && !rn_name_is(name, "+") && !rn_name_is(name, "*") &&
        !rn_name_is(name, "-") && !rn_name_is(name, "&") && !rn_name_is(name, "|"))
        return false;
    if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
    if (query) return sets(L, INTERSECT_P, a, argc, argv, out);
    switch (name->data[0]) {
    case '*':
        return argv[0].type == RN_STRING ? join(L, a, argv[0], out)
                                         : repeat(L, a, argv[0], out);
    case '+':
        if (argv[0].type != RN_ARRAY) return rn_fail(L, RN_TYPE, "expected an Array");
        return plus(L, a, argv[0].as.array, out);
    case '-': return sets(L, DIFFERENCE, a, argc, argv, out);
    case '&': return sets(L, INTERSECTION, a, argc, argv, out);
    default:  return sets(L, UNION, a, argc, argv, out);
    }
}
