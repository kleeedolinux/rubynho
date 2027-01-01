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

static void ascii_limits(rn_State *L)
{
    Value recv = STR("item-59999"), out = rn_nil();
    String *method = rn_string(L, "upcase", 6);
    assert(method);
    size_t used = rn_stats(L).memory_used;
    size_t limit = L->config.memory_limit;
    uint64_t budget = L->remaining;
    /* The ASCII path still charges for both scanning and producing the
     * output, but only needs space for the final independent String. */
    L->config.memory_limit = used + sizeof(String) + recv.as.str->len + 1;
    L->remaining = 2 * recv.as.str->len - 1;
    assert(!rn_string_method(L, recv, method, 0, NULL, rn_nil(), &out));
    assert(rn_status(L) == RN_LIMIT && rn_stats(L).memory_used == used);
    rn_clearerror(L);
    L->remaining = 2 * recv.as.str->len;
    assert(rn_string_method(L, recv, method, 0, NULL, rn_nil(), &out));
    assert(L->remaining == 0 && out.as.str != recv.as.str);
    TEXT(out, "ITEM-59999");
    TEXT(recv, "item-59999");
    L->remaining = budget;
    L->config.memory_limit = limit;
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
    /* A multibyte character may start on either side of a word boundary. */
    for (int64_t n = 0; n <= 24; ++n) {
        Value index = rn_int(n), suffix = STR("🍵é");
        Value prefix = invoke(L, STR("x"), "*", 1, &index, RN_OK);
        Value joined = invoke(L, prefix, "+", 1, &suffix, RN_OK);
        String *str = joined.as.str;
        assert(str->hash == rn_string_hash(str->data, str->len));
        check_int(invoke(L, joined, "length", 0, NULL, RN_OK), n + 2);
        TEXT(invoke(L, joined, "[]", 1, &index, RN_OK), "🍵");
    }
    TEXT(invoke(L, STR("aZ_1"), "swapcase", 0, NULL, RN_OK), "Az_1");
    TEXT(invoke(L, STR("iTEm"), "capitalize", 0, NULL, RN_OK), "Item");
    Value ascii = rn_symbol(L, "ascii", 5);
    TEXT(invoke(L, STR("éAb"), "upcase", 1, &ascii, RN_OK), "éAB");
    Value turkic = rn_symbol(L, "turkic", 6);
    TEXT(invoke(L, STR("i"), "upcase", 1, &turkic, RN_OK), "İ");
    Value sym = invoke(L, ascii, "upcase", 0, NULL, RN_OK);
    assert(sym.type == RN_SYMBOL && sym.as.str->frozen && rn_name_is(sym.as.str, "ASCII"));
    ascii_limits(L);
    limits(L);
    rn_close(L);
    return 0;
}
