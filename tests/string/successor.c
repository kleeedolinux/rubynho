#include "internal.h"
#include <assert.h>

static void check(rn_State *L, const char *bytes, size_t n, const char *expected, size_t m)
{
    Value src = rn_str(L, bytes, n);
    String *name = rn_string(L, "succ", 4);
    Value dest;
    assert(src.type == RN_STRING && name);
    assert(rn_string_method(L, src, name, 0, NULL, rn_nil(), &dest));
    assert(dest.type == RN_STRING && dest.as.str != src.as.str);
    assert(dest.as.str->len == m && !memcmp(dest.as.str->data, expected, m));
    assert(dest.as.str->hash == rn_string_hash(expected, m));
    assert(dest.as.str->data[m] == '\0');
    assert(src.as.str->len == n && !memcmp(src.as.str->data, bytes, n));
}

#define CHECK(src, dst) check(L, src, sizeof(src) - 1, dst, sizeof(dst) - 1)

static void mutation(rn_State *L)
{
    Value out, input = rn_str(L, "az", 2);
    String *name = rn_string(L, "next!", 5);
    assert(input.type == RN_STRING && name);
    assert(rn_string_method(L, input, name, 0, NULL, rn_nil(), &out));
    assert(out.as.str == input.as.str && rn_name_is(out.as.str, "ba"));
    assert(!rn_string_method(L, input, name, 1, &input, rn_nil(), &out));
    assert(rn_status(L) == RN_ARGUMENT && rn_name_is(input.as.str, "ba"));
    rn_clearerror(L);
    assert(rn_push(L, input));
    rn_gc(L);
    assert(rn_name_is(input.as.str, "ba"));
    assert(rn_pop(L, 1));

    Value sym = rn_symbol(L, "z", 1);
    name = rn_string(L, "next", 4);
    assert(sym.type == RN_SYMBOL && name);
    assert(rn_string_method(L, sym, name, 0, NULL, rn_nil(), &out));
    assert(out.type == RN_SYMBOL && out.as.str->frozen && rn_name_is(out.as.str, "aa"));
    assert(!rn_string_method(L, sym, name, 1, &sym, rn_nil(), &out));
    assert(rn_status(L) == RN_ARGUMENT);
    rn_clearerror(L);
    name = rn_string(L, "succ!", 5);
    assert(name && !rn_string_method(L, sym, name, 0, NULL, rn_nil(), &out));
    assert(rn_status(L) == RN_OK && rn_name_is(sym.as.str, "z"));
}

static void limits(rn_State *L)
{
    const size_t n = 65536;
    String *s = rn_string_new(L, n);
    assert(s);
    memset(s->data, 'z', n);
    rn_string_seal(s);
    uint64_t hash = s->hash;
    String *name = rn_string(L, "succ!", 5);
    Value recv = rn_obj(RN_STRING, s), out;
    assert(name);
    size_t limit = L->config.memory_limit;
    L->config.memory_limit = rn_stats(L).memory_used;
    assert(!rn_string_method(L, recv, name, 0, NULL, rn_nil(), &out));
    assert(rn_status(L) == RN_MEMORY && s->len == n && s->hash == hash);
    L->config.memory_limit = limit;
    rn_clearerror(L);
    L->remaining = 1;
    assert(!rn_string_method(L, recv, name, 0, NULL, rn_nil(), &out));
    assert(rn_status(L) == RN_LIMIT && s->len == n && s->hash == hash);
    rn_clearerror(L);
    L->remaining = L->config.instruction_limit;
    assert(rn_string_method(L, recv, name, 0, NULL, rn_nil(), &out));
    assert(out.as.str == s && s->len == n + 1 && s->data[s->len] == '\0');
    for (size_t i = 0; i < s->len; ++i) assert(s->data[i] == 'a');
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    CHECK("", "");
    CHECK("9z", "10a");
    CHECK("a!9", "a!10");
    CHECK("8!9", "9!0");
    CHECK("z\0z", "aa\0a");
    CHECK("\x7f\x7f", "\x01\0\0");
    CHECK("\xff\x7f", "\xff\x01\0");
    CHECK("a\xff", "b\xff");
    CHECK("\xff", "\x01\xff");
    CHECK("\u07ff", "\x01\xc2\x80");
    CHECK("\ud7ff", "\ue000");
    CHECK("\uffff", "\x01\u0800");
    CHECK("\U0010ffff", "\x01\U00010000");
    CHECK("９９", "１００");
    CHECK("𝟿", "𝟏𝟎");
    CHECK("ת", "אא");
    CHECK("h🍀", "i🍀");
    CHECK("ö", "ø");
    mutation(L);
    limits(L);
    rn_close(L);
    return 0;
}
