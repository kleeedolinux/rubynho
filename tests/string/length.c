#include "string/str.h"
#include <assert.h>

static void budgets(rn_State *L, const char *bytes, size_t len, int64_t count)
{
    String *s = rn_string(L, bytes, len);
    String *length = rn_string(L, "length", 6);
    String *upper = rn_string(L, "upcase", 6);
    assert(s && length && upper);
    Value recv = rn_obj(RN_STRING, s), out;
    uint64_t saved = L->remaining;
    for (int i = 0; i < 2; ++i) {
        L->remaining = len;
        assert(rn_string_method(L, recv, length, 0, NULL, rn_nil(), &out));
        assert(out.type == RN_INTEGER && out.as.i == count && !L->remaining);
    }
    L->remaining = len - 1;
    assert(!rn_string_method(L, recv, length, 0, NULL, rn_nil(), &out));
    assert(rn_status(L) == RN_LIMIT && !L->remaining);
    rn_clearerror(L);
    if (rn_str_ascii(s)) {
        L->remaining = 2 * len - 1;
        assert(!rn_string_method(L, recv, upper, 0, NULL, rn_nil(), &out));
        assert(rn_status(L) == RN_LIMIT && !L->remaining);
        rn_clearerror(L);
        L->remaining = 2 * len;
        assert(rn_string_method(L, recv, upper, 0, NULL, rn_nil(), &out));
        assert(out.as.str != s && rn_str_ascii(out.as.str) && !L->remaining);
    }
    L->remaining = saved;
}

static void boundaries(rn_State *L)
{
    for (size_t n = UINT16_MAX - 1; n <= UINT16_MAX + 1u; ++n) {
        String *s = rn_string_new(L, n + 1);
        assert(s);
        memset(s->data, 'a', n - 1);
        memcpy(s->data + n - 1, "é", 2);
        rn_string_seal(s);
        assert(rn_str_length(s) == n && !rn_str_ascii(s));
        assert(rn_push(L, rn_obj(RN_STRING, s)));
        rn_gc(L);
        assert(rn_str_length(s) == n && !rn_str_ascii(s));
        assert(rn_pop(L, 1));
    }
}

static void expect(rn_State *L, const char *source)
{
    assert(rn_eval(L, source) == RN_OK);
    assert(rn_type(L, -1) == RN_BOOL && rn_toboolean(L, -1));
    assert(rn_pop(L, 1));
}

static void case_hashes(rn_State *L)
{
    static const char *const names[] = {"upcase", "downcase", "capitalize", "swapcase"};
    unsigned char bytes[256];
    for (unsigned i = 0; i < sizeof bytes; ++i) bytes[i] = (unsigned char)i;
    Value source = rn_str(L, (const char *)bytes, sizeof bytes);
    Value ascii = rn_symbol(L, "ascii", 5);
    assert(source.type == RN_STRING && ascii.type == RN_SYMBOL);
    size_t length = rn_str_length(source.as.str);
    for (size_t i = 0; i < sizeof names / sizeof *names; ++i) {
        Value out;
        String *name = rn_string(L, names[i], strlen(names[i]));
        assert(name && rn_string_method(L, source, name, 1, &ascii, rn_nil(), &out));
        String *s = out.as.str;
        assert(s != source.as.str && s->len == sizeof bytes);
        assert(rn_str_length(s) == length && !rn_str_ascii(s));
        assert(!memcmp(s->data + 128, bytes + 128, 128));
        assert(s->hash == rn_string_hash(s->data, s->len));
    }
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    budgets(L, "a\0Z", 3, 3);
    budgets(L, "é🍵", 6, 2);
    budgets(L, "\xc3", 1, 1);
    boundaries(L);
    case_hashes(L);

    /* Split bytes initially count individually, then form one character.
     * Repeat the edit on existing storage after growing the receiver. */
    expect(L, "s='é'.byteslice(0,1); a=s; n=s.length; "
              "bad=!s.ascii_only? && !s.valid_encoding?; a << 'é'.byteslice(1,1); "
              "bad && n==1 && s.length==1 && s.upcase=='É'");
    expect(L, "s='a'; s << 'b'; s.size; s.setbyte(0,195); s.setbyte(1,169); "
              "s.length==1 && !s.ascii_only? && s.valid_encoding? && s.upcase=='É'");
    expect(L, "s='é'; s.size; s.clear; s << 'x'; s.length; s.replace('ß'); "
              "s.upcase!; s.size==2 && s=='SS' && s.ascii_only?");
    expect(L, "s='abc'; s.length; s[0,2]='🍵'; s.length==2 && !s.ascii_only?");
    expect(L, "s='é'.byteslice(1,1); s.length; s.upcase(:ascii).length==1 && "
              "!s.upcase(:ascii).valid_encoding?");
    expect(L, "s='abc'; i=0; n=0; while i<100; n+=s.length; "
              "s.replace(i%2==0 ? 'é' : 'abc'); i+=1; end; n==200");
    rn_close(L);
    return 0;
}
