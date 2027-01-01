#include "internal.h"
#include <assert.h>

/* Preserve embedded NUL bytes in both inputs and expectations. */
#define STR(literal) rn_str(L, literal, sizeof(literal) - 1)
#define TEXT(v, literal) check_bytes(v, literal, sizeof(literal) - 1)

static void check_bytes(Value v, const char *bytes, size_t len)
{
    assert(v.type == RN_STRING && v.as.str->len == len);
    assert(memcmp(v.as.str->data, bytes, len) == 0);
}

static void check_int(Value v, int64_t expected)
{
    assert(v.type == RN_INTEGER && v.as.i == expected);
}

static Value invoke(rn_State *L, Value recv, const char *name, int argc,
                    const Value *args, rn_Status expected)
{
    String *method = rn_string(L, name, strlen(name));
    Value out = rn_nil();
    assert(method && rn_status(L) == RN_OK);
    bool ok = rn_string_method(L, recv, method, argc, args, rn_nil(), &out);
    assert(ok == (expected == RN_OK) && rn_status(L) == expected);
    if (!ok) rn_clearerror(L);
    return out;
}

static void limits(rn_State *L)
{
    Value recv = STR("  bounded  "), out = rn_nil();
    String *strip = rn_string(L, "strip", 5);
    assert(strip && rn_status(L) == RN_OK);
    /* Set the remaining budgets after allocating the test inputs. */
    uint64_t remaining = L->remaining;
    L->remaining = 1;
    bool ok = rn_string_method(L, recv, strip, 0, NULL, rn_nil(), &out);
    assert(!ok && rn_status(L) == RN_LIMIT && L->remaining == 0);
    rn_clearerror(L);
    L->remaining = remaining;

    size_t limit = L->config.memory_limit;
    L->config.memory_limit = rn_stats(L).memory_used;
    ok = rn_string_method(L, recv, strip, 0, NULL, rn_nil(), &out);
    assert(!ok && rn_status(L) == RN_MEMORY);
    assert(rn_stats(L).memory_used == L->config.memory_limit);
    rn_clearerror(L);
    L->config.memory_limit = limit;
    TEXT(invoke(L, recv, "strip", 0, NULL, RN_OK), "bounded");
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    Value s = STR("🍵é\0a");
    check_int(invoke(L, s, "length", 0, NULL, RN_OK), 4);
    check_int(invoke(L, s, "bytesize", 0, NULL, RN_OK), 8);
    TEXT(invoke(L, s, "reverse", 0, NULL, RN_OK), "a\0é🍵");
    Value span[] = {rn_int(-3), rn_int(2)};
    TEXT(invoke(L, s, "[]", 1, span, RN_OK), "é");
    TEXT(invoke(L, s, "slice", 2, span, RN_OK), "é\0");
    TEXT(invoke(L, s, "byteslice", 2, span, RN_OK), "\xa9\0");
    Value past = rn_int(INT64_MIN);
    Value missing = invoke(L, s, "[]", 1, &past, RN_OK);
    assert(missing.type == RN_NIL);

    Value other = STR("a\0y");
    check_int(invoke(L, STR("a\0x"), "<=>", 1, &other, RN_OK), -1);
    TEXT(invoke(L, STR("a\0b"), "upcase", 0, NULL, RN_OK), "A\0B");
    TEXT(invoke(L, STR("a\0b"), "*", 1, &span[1], RN_OK), "a\0ba\0b");
    Value selectors[] = {STR("A-Z"), STR("XZ")};
    TEXT(invoke(L, STR("XYZgemXYZ"), "strip", 2, selectors, RN_OK), "YZgemXY");
    Value invalid = STR("z-a");
    invoke(L, s, "strip", 1, &invalid, RN_ARGUMENT);
    invoke(L, s, "strip", 1, span, RN_TYPE);
    invoke(L, s, "slice", 0, NULL, RN_ARGUMENT);
    limits(L);
    rn_close(L);
    return 0;
}
