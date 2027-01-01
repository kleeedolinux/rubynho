#include "local.h"

/* Optional, immutable pair. A default proc can reset its own default or
 * mutate the hash, so preserve the proc independently across the call. */
static bool fallback(rn_State *L, Hash *h, Value key, Value *out)
{
    Value proc = rn_array_get(h->defaults, 1);
    if (proc.type == RN_NIL) {
        *out = rn_array_get(h->defaults, 0);
        return true;
    }
    size_t top = L->top;
    bool ok = rn_push(L, proc) && rn_push(L, rn_obj(RN_HASH, h)) && rn_push(L, key) &&
              rn_call_proc(L, proc, 2, L->stack + top + 1, out);
    L->top = top;
    return ok;
}

bool col_get(rn_State *L, Hash *h, Value key, Value *out)
{
    size_t i;
    if (!col_lookup(L, h, key, &i)) return false;
    if (i == SIZE_MAX && h->defaults) return fallback(L, h, key, out);
    *out = i == SIZE_MAX ? rn_nil() : h->entries[i].value;
    return true;
}

bool col_dig(rn_State *L, Value recv, int argc, const Value *argv, Value *out)
{
    if (argc < 1) return rn_fail(L, RN_ARGUMENT, "expected at least one key");
    for (int i = 0; i < argc && recv.type != RN_NIL; ++i) {
        if (!rn_charge(L, 1)) return false;
        if (recv.type == RN_HASH) {
            if (!col_get(L, recv.as.hash, argv[i], &recv)) return false;
        } else if (recv.type == RN_ARRAY) {
            int64_t index;
            if (!col_as_index(L, argv[i], &index)) return false;
            recv = rn_array_get(recv.as.array, index);
        } else {
            return rn_fail(L, RN_TYPE, "value does not support dig");
        }
    }
    *out = recv;
    return true;
}

/* Move entries only after all limit checks and allocations succeed. */
static bool remove_entry(rn_State *L, Hash *h, size_t i, bool pair, Value *out)
{
    size_t tail = h->len - i - 1;
    if (!rn_charge(L, tail + h->len + (h->slots ? h->cap * 2 : 0))) return false;
    Entry *e = &h->entries[i];
    if (pair) {
        Array *a = rn_array(L, 2);
        if (!a) return false;
        a->items[0] = e->key;
        a->items[1] = e->value;
        a->len = 2;
        *out = rn_obj(RN_ARRAY, a);
    } else {
        *out = e->value;
    }
    return col_remove(L, h, i);
}

bool col_hash_access(RN_METHOD_ARGS)
{
    Hash *h = recv.as.hash;
    if (rn_name_is(name, "[]")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one key");
        return col_get(L, h, argv[0], out);
    } else if (rn_name_is(name, "[]=") || rn_name_is(name, "store")) {
        if (argc != 2) return rn_fail(L, RN_ARGUMENT, "expected key and value");
        if (!rn_hash_set(L, h, argv[0], argv[1])) return false;
        *out = argv[1];
    } else if (rn_name_is(name, "default")) {
        if (argc > 1) return rn_fail(L, RN_ARGUMENT, "expected zero or one key");
        if (argc) return fallback(L, h, argv[0], out);
        *out = rn_array_get(h->defaults, 0);
    } else if (rn_name_is(name, "default_proc")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        *out = rn_array_get(h->defaults, 1);
    } else if (rn_name_is(name, "default=") || rn_name_is(name, "default_proc=")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected a default");
        bool proc = rn_name_is(name, "default_proc=");
        if (proc && argv[0].type != RN_NIL && argv[0].type != RN_PROC)
            return rn_fail(L, RN_TYPE, "expected a Proc");
        Array *pair = NULL;
        if (argv[0].type != RN_NIL) {
            pair = rn_array(L, 2);
            if (!pair) return false;
            pair->items[0] = proc ? rn_nil() : argv[0];
            pair->items[1] = proc ? argv[0] : rn_nil();
            pair->len = 2;
        }
        rn_gc_preserve(L, rn_obj(RN_ARRAY, h->defaults));
        h->defaults = pair;
        *out = argv[0];
    } else if (rn_name_is(name, "key?") || rn_name_is(name, "has_key?") ||
               rn_name_is(name, "include?") || rn_name_is(name, "member?")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one key");
        size_t i;
        if (!col_lookup(L, h, argv[0], &i)) return false;
        *out = rn_bool(i != SIZE_MAX);
    } else if (rn_name_is(name, "value?") || rn_name_is(name, "has_value?") ||
               rn_name_is(name, "key")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one value");
        bool key = rn_name_is(name, "key");
        *out = key ? rn_nil() : rn_bool(false);
        for (size_t i = 0; i < h->len; ++i) {
            bool match;
            if (!rn_charge(L, 1) ||
                !col_equal_budget(L, h->entries[i].value, argv[0], &match)) return false;
            if (match) {
                *out = key ? h->entries[i].key : rn_bool(true);
                break;
            }
        }
    } else if (rn_name_is(name, "fetch") || rn_name_is(name, "delete")) {
        bool fetch = rn_name_is(name, "fetch");
        if (argc != 1 && !(fetch && argc == 2))
            return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
        size_t i;
        if (!col_lookup(L, h, argv[0], &i)) return false;
        if (i != SIZE_MAX) {
            if (!fetch) return remove_entry(L, h, i, false, out);
            *out = h->entries[i].value;
        } else if (block.type != RN_NIL) {
            /* The block may resize or clear the receiver. */
            return rn_call_proc(L, block, 1, argv, out);
        } else if (fetch && argc == 1) {
            return rn_fail(L, RN_KEY, "key not found");
        } else {
            *out = fetch ? argv[1] : rn_nil();
        }
    } else if (rn_name_is(name, "shift")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        if (h->len) return remove_entry(L, h, 0, true, out);
        return fallback(L, h, rn_nil(), out);
    } else if (rn_name_is(name, "clear")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        if (h->len) {
            if (h->slots && !rn_charge(L, h->cap * 2)) return false;
            rn_gc_before_bulk(L, &h->obj);
            h->len = 0;
            col_reindex(h);
        }
        *out = recv;
    } else if (rn_name_is(name, "keys") || rn_name_is(name, "values") ||
               rn_name_is(name, "values_at")) {
        bool keys = rn_name_is(name, "keys");
        bool at = rn_name_is(name, "values_at");
        if (!at && argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        size_t count = at ? (size_t)argc : h->len;
        if (!rn_charge(L, count)) return false;
        Array *a = rn_array(L, count);
        if (!a) return false;
        if (at && !rn_push(L, rn_obj(RN_ARRAY, a))) return false;
        for (size_t i = 0; i < count; ++i) {
            if (at) {
                if (!col_get(L, h, argv[i], &a->items[i])) {
                    --L->top;
                    return false;
                }
            } else a->items[i] = keys ? h->entries[i].key : h->entries[i].value;
            ++a->len;
        }
        if (at) --L->top;
        *out = rn_obj(RN_ARRAY, a);
    } else return false;
    return true;
}
