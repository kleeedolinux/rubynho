#include "internal.h"
#include <assert.h>

static void check(rn_State *L, Value v, bool inspect, const char *expected) {
    String *actual = rn_format(L, v, inspect);
    assert(actual && rn_name_is(actual, expected));
}

int main(void) {
    rn_State *L = rn_open();
    assert(L);
    check(L, rn_nil(), false, "");
    check(L, rn_nil(), true, "nil");
    check(L, rn_int(INT64_MIN), false, "-9223372036854775808");
    check(L, rn_float(-0.0), true, "-0.0");
    check(L, rn_float(1e-7), true, "1.0e-07");
    check(L, rn_str(L, "\0\n\"#{", 5), true, "\"\\u0000\\n\\\"\\#{\"");
    check(L, rn_symbol(L, "a b", 3), true, ":\"a b\"");
    check(L, rn_str(L, "\xff", 1), true, "\"\\xFF\"");

    Value h = rn_obj(RN_HASH, rn_hash(L));
    Value a = rn_obj(RN_ARRAY, rn_array(L, 0));
    assert(rn_hash_set(L, h.as.hash, rn_symbol(L, "test", 4), a));
    assert(rn_hash_set(L, h.as.hash, rn_str(L, "x", 1), rn_int(42)));
    assert(rn_array_push(L, a.as.array, h));
    assert(rn_array_push(L, a.as.array, h));
    check(L, a, false, "[{test: [...], \"x\" => 42}, {test: [...], \"x\" => 42}]");
    check(L, h, true, "{test: [{...}, {...}], \"x\" => 42}");

    Value nested = rn_nil();
    for (int depth = 0; depth <= RN_MAX_DEPTH; ++depth) {
        Array *parent = rn_array(L, 1);
        assert(parent && rn_array_push(L, parent, nested));
        nested = rn_obj(RN_ARRAY, parent);
    }
    size_t bytes = rn_stats(L).memory_used;
    assert(!rn_format(L, nested, true) && rn_status(L) == RN_LIMIT);
    assert(rn_stats(L).memory_used == bytes);
    rn_clearerror(L);
    L->remaining = 4;
    assert(!rn_format(L, h, true) && rn_status(L) == RN_LIMIT);
    assert(rn_stats(L).memory_used == bytes);
    rn_close(L);
    return 0;
}
