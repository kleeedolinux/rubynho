#include "local.h"
#include "object/object.h"

/* Array and Hash fetch_values both distinguish an absent slot from one
 * containing nil. The block sees the original argument and can resize or
 * clear its receiver. Keep previous results alive across every callback. */
static bool fetch_many(rn_State *L, Value recv, int argc, const Value *argv,
                       Value block, Value *out)
{
    if (!rn_charge(L, (size_t)argc)) return false;
    Array *result = rn_array(L, (size_t)argc);
    if (!result) return false;
    if (block.type != RN_NIL && !rn_push(L, rn_obj(RN_ARRAY, result))) return false;
    for (int i = 0; i < argc; ++i) {
        Value item;
        bool found;
        if (recv.type == RN_ARRAY) {
            Array *a = recv.as.array;
            int64_t pos;
            if (!col_as_index(L, argv[i], &pos)) return false;
            if (pos < 0) pos += (int64_t)a->len;
            found = pos >= 0 && (uint64_t)pos < a->len;
            if (found) item = a->items[pos];
        } else {
            Hash *h = recv.as.hash;
            size_t pos;
            if (!col_lookup(L, h, argv[i], &pos)) return false;
            found = pos != SIZE_MAX;
            if (found) item = h->entries[pos].value;
        }
        if (!found) {
            if (block.type == RN_NIL)
                return recv.type == RN_ARRAY ? rn_fail(L, RN_INDEX, "array index out of bounds")
                                             : rn_fail(L, RN_KEY, "key not found");
            if (!rn_call_proc(L, block, 1, argv + i, &item)) return false;
        }
        result->items[result->len++] = item;
    }
    *out = rn_obj(RN_ARRAY, result);
    return true;
}

/* The enclosing operation resets the stack. Reuse a single immutable
 * method name per scan, so repeated lookups can hit the dispatch cache. */
static bool collection_name(rn_State *L, String **name, const char *text)
{
    if (*name) return true;
    Value symbol = rn_symbol(L, text, strlen(text));
    if (symbol.type != RN_SYMBOL || !rn_push(L, symbol)) return false;
    *name = symbol.as.str;
    return true;
}

/* A comparison can clear a collection and force GC. Keep both operands
 * and any other component of the potential match alive across ==. */
bool col_item_equal(rn_State *L, Value lhs, Value rhs, Value keep, String **eq, bool *same)
{
    if (lhs.type != RN_OBJECT && lhs.type != RN_CLASS)
        return col_equal_budget(L, lhs, rhs, same);
    if (lhs.type == rhs.type && lhs.as.obj == rhs.as.obj) {
        *same = true;
        return true;
    }
    if (!collection_name(L, eq, "==")) return false;
    size_t top = L->top;
    Value result;
    bool ok = rn_push(L, lhs) && rn_push(L, rhs) && rn_push(L, keep) &&
              rn_send(L, lhs, *eq, 1, &rhs, rn_nil(), &result);
    L->top = top;
    if (ok) *same = rn_truthy(result);
    return ok;
}

/* Implicit conversion is stricter than Kernel.Array or Kernel.Hash.
 * Keep the method name rooted and reuse it across the rows of an assoc. */
static bool collection_hook(rn_State *L, Value recv, String **name, const char *hook,
                            Value *out)
{
    *out = rn_nil();
    if (recv.type != RN_OBJECT && recv.type != RN_CLASS) return true;
    if (!collection_name(L, name, hook)) return false;
    Value method;
    Class *owner;
    if (!obj_lookup(L, recv, *name, &owner, &method)) return L->status == RN_OK;
    if (!rn_truthy(method)) return true;
    if (!rn_push(L, recv)) return false;
    bool ok = obj_invoke(L, recv, owner, method, 0, NULL, rn_nil(), out);
    --L->top;
    return ok;
}

bool col_to_hash(rn_State *L, Value value, Hash **result)
{
    if (value.type != RN_HASH) {
        String *name = NULL;
        if (!collection_hook(L, value, &name, "to_hash", &value)) return false;
        if (value.type != RN_HASH) return rn_fail(L, RN_TYPE, "expected a Hash");
        if (!rn_push(L, value)) return false;
    }
    *result = value.as.hash;
    return true;
}

/* Array#assoc returns the original row. A Hash has no row object, so
 * materialize only the matching pair. Comparison uses ==, even for keys. */
static bool association(rn_State *L, Value recv, Value wanted, bool reverse, Value *out)
{
    bool array = recv.type == RN_ARRAY;
    size_t count = array ? recv.as.array->len : recv.as.hash->len;
    String *convert = NULL, *eq = NULL;
    *out = rn_nil();
    for (size_t i = 0; i < count; ++i) {
        if (!rn_charge(L, 1)) return false;
        Value row = rn_nil(), pair[2], item;
        if (array) {
            Array *a = recv.as.array;
            if (i >= a->len) break;
            row = a->items[i];
            if (row.type == RN_OBJECT || row.type == RN_CLASS) {
                if (!collection_hook(L, row, &convert, "to_ary", &row)) return false;
                if (row.type != RN_NIL && row.type != RN_ARRAY)
                    return rn_fail(L, RN_TYPE, "to_ary must return an Array");
            }
            if (row.type != RN_ARRAY || row.as.array->len <= (size_t)reverse) continue;
            item = row.as.array->items[reverse];
        } else {
            Hash *h = recv.as.hash;
            if (i >= h->len) break;
            pair[0] = h->entries[i].key;
            pair[1] = h->entries[i].value;
            item = pair[reverse];
        }
        /* Array compares the candidate against the argument. Hash
         * compares in reverse order. Preserve the row for either result. */
        Value lhs = array ? item : wanted, rhs = array ? wanted : item;
        Value keep = array ? row : pair[!reverse];
        bool same;
        if (!col_item_equal(L, lhs, rhs, keep, &eq, &same)) return false;
        if (same) {
            *out = array ? row : rn_obj(RN_ARRAY, rn_array_copy(L, pair, 2));
            return out->type == RN_ARRAY;
        }
    }
    return true;
}

bool col_lookup_method(RN_METHOD_ARGS)
{
    size_t top = L->top;
    bool ok;
    if (rn_name_is(name, "fetch_values")) ok = fetch_many(L, recv, argc, argv, block, out);
    else {
        bool reverse = rn_name_is(name, "rassoc");
        if (!reverse && !rn_name_is(name, "assoc")) return false;
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        ok = association(L, recv, argv[0], reverse, out);
    }
    L->top = top;
    return ok;
}
