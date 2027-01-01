#include "str.h"
#include "core/sequence.h"
#include "object/object.h"

static bool upto_digits(const String *s)
{
    if (!s->len) return false;
    for (size_t i = 0; i < s->len; ++i)
        if (s->data[i] < '0' || s->data[i] > '9') return false;
    return true;
}

/* Compare decimal strings without integer conversion or a precision limit.
 * The successor itself preserves the width of the starting string. */
static int upto_compare(const String *a, const String *b, bool decimal)
{
    const char *x = a->data, *y = b->data;
    size_t n = a->len, m = b->len;
    if (decimal) {
        while (n && *x == '0') { ++x; --n; }
        while (m && *y == '0') { ++y; --m; }
        if (n != m) return n < m ? -1 : 1;
    }
    int cmp = memcmp(x, y, n < m ? n : m);
    return cmp ? cmp : (n > m) - (n < m);
}

/* Ruby defers conversion of the endpoint until the enumerator runs. */
static bool upto_endpoint(rn_State *L, Value input, Value *end)
{
    String *key = rn_string(L, "to_str", 6);
    if (!key) return false;
    Class *owner;
    Value method;
    if (obj_lookup(L, input, key, &owner, &method) && rn_truthy(method)) {
        if (!obj_invoke(L, input, owner, method, 0, NULL, rn_nil(), end)) return false;
        if (end->type == RN_STRING) return true;
    }
    return L->status == RN_OK && rn_fail(L, RN_TYPE, "expected a String endpoint");
}

Array *rn_str_walk(rn_State *L, const Range *range)
{
    Value end = range->end;
    if (range->upto && end.type != RN_STRING && !upto_endpoint(L, end, &end))
        return NULL;
    if (end.type != RN_NIL && end.type != range->start.type) {
        rn_fail(L, RN_TYPE, "mismatched range endpoints");
        return NULL;
    }
    const String *a = range->start.as.str;
    const String *b = end.type == RN_NIL ? NULL : end.as.str;
    if (!rn_charge(L, 1 + (uint64_t)a->len + (b ? b->len : 0))) return NULL;
    Value state[WALK_COUNT] = {0};
    bool decimal = b && upto_digits(a) && upto_digits(b);
    if (b) {
        int order = upto_compare(a, b, decimal);
        if (order > 0 || (!order && (range->exclusive || !a->len)))
            return rn_array_copy(L, state, WALK_COUNT);
        /* Two ASCII bytes walk the code table, including punctuation.
         * Decimal bounds are fixed on entry. General bounds use the
         * successor of the original endpoint as a second stop condition. */
        if (a->len == 1 && b->len == 1 && (unsigned char)a->data[0] < 128 &&
            (unsigned char)b->data[0] < 128) {
            state[WALK_STOP] = rn_int(b->data[0]);
        } else if (decimal) {
            state[WALK_END] = rn_str(L, b->data, b->len);
        } else {
            state[WALK_END] = end;
            state[WALK_STOP] = rn_obj(RN_STRING, rn_str_successor(L, b));
        }
        if (L->status != RN_OK) return NULL;
    }
    state[WALK_NEXT] = rn_str(L, a->data, a->len);
    if (L->status != RN_OK) return NULL;
    return rn_array_copy(L, state, WALK_COUNT);
}

/* Compute the successor before yielding. Even a block that mutates its
 * argument cannot change the next item or invalidate a saved byte span. */
bool rn_str_advance(rn_State *L, const Range *range, Array *walk, Value *item)
{
    Value current = walk->items[WALK_NEXT], end = walk->items[WALK_END];
    Value stop = walk->items[WALK_STOP], next = rn_nil();
    if (current.type == RN_NIL || !rn_charge(L, 1)) return false;
    String *s = current.as.str;
    if (stop.type == RN_INTEGER) {
        int byte = (unsigned char)s->data[0];
        int last = (int)stop.as.i - (int)range->exclusive;
        if (byte < last) {
            char ch = (char)(byte + 1);
            next = rn_str(L, &ch, 1);
        }
    } else {
        bool last = false;
        if (end.type != RN_NIL) {
            if (!rn_charge(L, (uint64_t)s->len + end.as.str->len)) return false;
            bool decimal = stop.type == RN_NIL;
            last = !upto_compare(s, end.as.str, decimal);
            if ((last && range->exclusive) || (!decimal && !upto_compare(s, stop.as.str, false))) {
                rn_array_set(L, walk, WALK_NEXT, rn_nil());
                return false;
            }
        }
        if (!last && s->len) {
            String *p = rn_str_successor(L, s);
            if (!p) return false;
            if (stop.type == RN_NIL || p->len <= end.as.str->len)
                next = rn_obj(RN_STRING, p);
        }
    }
    if (L->status != RN_OK || !rn_array_set(L, walk, WALK_NEXT, next)) return false;
    if (range->start.type == RN_SYMBOL) {
        s->frozen = true;
        current.type = RN_SYMBOL;
    }
    *item = current;
    return true;
}

bool rn_str_upto(RN_METHOD_ARGS)
{
    (void)name;
    if (argc < 1 || argc > 2) return rn_fail(L, RN_ARGUMENT, "expected 1..2 arguments");
    bool exclusive = argc == 2 && rn_truthy(argv[1]);
    if (block.type == RN_NIL) {
        Range *r = rn_alloc_obj(L, RN_RANGE_VALUE, sizeof(*r));
        if (!r) return false;
        r->start = recv;
        r->end = argv[0];
        r->exclusive = exclusive;
        r->upto = true;
        return rn_seq_new(L, rn_obj(RN_RANGE_VALUE, r), rn_nil(), EACH, out);
    }
    Range range = {.start = recv, .end = argv[0], .exclusive = exclusive, .upto = true};
    Array *walk = rn_str_walk(L, &range);
    size_t top = L->top;
    if (!walk || !rn_push(L, rn_obj(RN_ARRAY, walk))) return false;
    Value item;
    bool ok = true;
    while (rn_str_advance(L, &range, walk, &item)) {
        if (!rn_str_emit(L, NULL, block, item)) { ok = false; break; }
    }
    L->top = top;
    *out = recv;
    return ok && L->status == RN_OK;
}
