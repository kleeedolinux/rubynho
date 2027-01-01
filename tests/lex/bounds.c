#include "lex/lex.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void parts(Token t)
{
    size_t cursor = 0;
    Token part;
    for (;;) {
        size_t before = cursor;
        bool more = t.kind == TK_WORDS ? lex_word(t, &cursor, &part)
                                       : lex_segment(t, &cursor, &part);
        if (!more) return;
        assert(cursor > before && cursor <= t.len);
        assert(part.start >= t.start && part.start <= t.start + t.len);
        assert(part.len <= (size_t)(t.start + t.len - part.start));
        if (part.kind == TK_ERROR) return;
        if (part.kind != TK_STRING) continue;
        char *buf = malloc(part.len ? part.len : 1);
        assert(buf);
        size_t written = 0;
        const char *error = NULL;
        bool ok = lex_decode(t, part, buf, part.len, &written, &error);
        assert(ok ? written <= part.len : error && *error);
        free(buf);
    }
}

/* Use an exact allocation so sanitizers catch a read at src[len]. */
static void check(const char *bytes, size_t len)
{
    char *src = malloc(len ? len : 1);
    assert(src);
    memcpy(src, bytes, len);
    Lexer l;
    lex_init(&l, src, len);
    for (;;) {
        size_t pos = l.pos;
        Token t = lex_next(&l);
        assert(t.kind >= TK_EOF && t.kind < TK_COUNT);
        assert(l.pos <= len && t.line && t.column);
        assert(t.start >= src + pos && t.start <= src + l.pos);
        assert(t.len <= (size_t)(src + l.pos - t.start));
        if (t.kind == TK_EOF) {
            assert(!t.len && l.pos == len);
            assert(lex_next(&l).kind == TK_EOF && l.pos == len);
            break;
        }
        assert(l.pos > pos);
        if (t.kind == TK_ERROR) assert(t.error && *t.error);
        if (t.kind == TK_STRING || t.kind == TK_SYMBOL || t.kind == TK_WORDS)
            parts(t);
    }
    free(src);
}

int main(void)
{
    static const char sample[] =
        "\xef\xbb\xbf" "v = \"x\\\"#{f(\"#{2}\")}\\u{1F601}\"\r\n"
        "%q{a\\}b}; %W[a b\\ c #{x}]; :sym # tail\n=begin\ntext\n=end\n\\\r\n\0"
        "s = <<~TEXT\r\n  #{x} #@y\n  text\nTEXT\r\n"
        "0x1_a **= 2.5e-8; @x&.f(\xf0\x9f\x90\x88)";
    for (size_t n = 0; n < sizeof sample; ++n) check(sample, n);

    unsigned char bytes[64];
    uint32_t seed = 1;
    for (unsigned i = 0; i < 1024; ++i) {
        bytes[0] = (unsigned char)i;
        for (size_t j = 1; j < sizeof bytes; ++j) {
            seed = seed * 1664525u + 1013904223u;
            bytes[j] = (unsigned char)(seed >> 24);
        }
        check((const char *)bytes, sizeof bytes);
    }

    /* Nested interpolation must stop at a depth limit before stack exhaustion. */
    char deep[3 * 2048];
    for (size_t i = 0; i < sizeof deep; i += 3) memcpy(deep + i, "\"#{", 3);
    Lexer l;
    lex_init(&l, deep, sizeof deep);
    Token t = lex_next(&l);
    assert(t.kind == TK_ERROR && t.error && l.pos && l.pos < sizeof deep);
    return 0;
}
