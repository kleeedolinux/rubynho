#include "local.h"

static bool copy(rn_State *L, Value recv, Value *out)
{
    if (recv.type == RN_ARRAY) {
        const Array *src = recv.as.array;
        if (!rn_charge(L, src->len)) return false;
        Array *dst = rn_array(L, src->len);
        if (!dst) return false;
        if (src->len) memcpy(dst->items, src->items, src->len * sizeof(Value));
        dst->len = src->len;
        *out = rn_obj(RN_ARRAY, dst);
    } else {
        const Hash *src = recv.as.hash;
        if (!rn_charge(L, src->len)) return false;
        Hash *dst = rn_hash(L);
        if (!dst) return false;
        dst->defaults = src->defaults;
        for (size_t i = 0; i < src->len; ++i)
            if (!rn_hash_set(L, dst, src->entries[i].key, src->entries[i].value)) return false;
        *out = rn_obj(RN_HASH, dst);
    }
    return true;
}

static bool array_compare(rn_State *L, Array *a, Value other, Value *out)
{
    if (other.type != RN_ARRAY) {
        *out = rn_nil();
        return true;
    }
    const Array *b = other.as.array;
    if (a != b) {
        for (size_t i = 0; i < a->len && i < b->len; i++) {
            Value left = a->items[i], right = b->items[i];
            bool same;
            if (!rn_charge(L, 1) || !col_equal_budget(L, left, right, &same)) return false;
            if (!same) {
                if (!rn_enter(L)) return false;
                bool ok = rn_binary(L, OP_CMP, left, right, out);
                rn_leave(L);
                return ok;
            }
        }
    }
    *out = rn_int((a->len > b->len) - (a->len < b->len));
    return true;
}

bool rn_collection_method(RN_METHOD_ARGS)
{
    bool array = recv.type == RN_ARRAY;
    if (!array && recv.type != RN_HASH) return false;
#define TRY(method) do { \
    if (method(L, recv, name, argc, argv, block, out)) return true; \
    if (L->status != RN_OK || L->unwind_target.type != RN_NIL) return false; \
} while (0)
    if (array) {
        if (name->len && name->data[0] == '<' && rn_name_is(name, "<<"))
            return col_mutate(L, recv, name, argc, argv, block, out);
        TRY(col_index);
    } else {
        TRY(col_hash_access);
    }
    if (rn_name_is(name, "length") || rn_name_is(name, "size") || rn_name_is(name, "empty?")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        size_t n = array ? recv.as.array->len : recv.as.hash->len;
        *out = rn_name_is(name, "empty?") ? rn_bool(!n) : rn_int((int64_t)n);
        return true;
    }
    if (rn_name_is(name, "dig")) return col_dig(L, recv, argc, argv, out);
    /* Ruby's built-in Hash ignores the key hint and returns the whole
     * receiver. Custom classes may use the hint to build a smaller hash. */
    if (array ? rn_name_is(name, "deconstruct") : rn_name_is(name, "deconstruct_keys")) {
        int expected = array ? 0 : 1;
        if (argc != expected)
            return rn_fail(L, RN_ARGUMENT, "wrong number of arguments (given %d, expected %d)",
                           argc, expected);
        *out = recv;
        return true;
    }
    if (rn_name_is(name, "dup") || rn_name_is(name, "clone")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        return copy(L, recv, out);
    }
    if ((array && (rn_name_is(name, "to_a") || rn_name_is(name, "to_ary"))) ||
        (!array && (rn_name_is(name, "to_hash") ||
                    (rn_name_is(name, "to_h") && block.type == RN_NIL)))) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        *out = recv;
        return true;
    }
    if (rn_name_is(name, "==") || rn_name_is(name, "eql?") || rn_name_is(name, "===")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        bool same;
        bool ok = rn_name_is(name, "eql?") ? col_eql_budget(L, recv, argv[0], &same)
                                           : col_equal_budget(L, recv, argv[0], &same);
        if (ok) *out = rn_bool(same);
        return ok;
    }
    if (array) {
        if (rn_name_is(name, "include?") || rn_name_is(name, "member?")) {
            if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
            bool match = false;
            for (size_t i = 0; i < recv.as.array->len && !match; ++i)
                if (!rn_charge(L, 1) ||
                    !col_equal_budget(L, recv.as.array->items[i], argv[0], &match)) return false;
            *out = rn_bool(match);
            return true;
        }
        if (rn_name_is(name, "<=>")) {
            if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
            return array_compare(L, recv.as.array, argv[0], out);
        }
        TRY(col_mutate);
        TRY(col_operators);
        TRY(col_transform);
        TRY(col_sort);
        TRY(col_filter);
    } else {
        TRY(col_hash_transform);
    }
#undef TRY
    return false;
}
