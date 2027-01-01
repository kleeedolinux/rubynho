#include "lex/lex.h"

#include <assert.h>
#include <string.h>

static Token literal(const char *src, TokenKind kind)
{
    Lexer l;
    lex_init(&l, src, strlen(src));
    Token t = lex_next(&l);
    assert(t.kind == kind);
    if (kind == TK_ERROR) {
        assert(t.error && *t.error);
    } else {
        assert(t.start == src && t.len == strlen(src));
        assert(lex_next(&l).kind == TK_EOF);
    }
    return t;
}

static void check_bytes(Token lit, Token part, const char *want, size_t len)
{
    size_t n = 0;
    char buf[64];
    const char *error = NULL;
    assert(part.len < sizeof buf);
    memset(buf, '?', sizeof buf);
    assert(lex_decode(lit, part, buf, part.len, &n, &error));
    assert(n == len && !memcmp(buf, want, n) && buf[part.len] == '?');
}

static void decoded(const char *src, TokenKind kind, const char *want, size_t len)
{
    Token lit = literal(src, kind), part;
    size_t cursor = 0;
    assert(lex_segment(lit, &cursor, &part) && part.kind == TK_STRING);
    check_bytes(lit, part, want, len);
    assert(!lex_segment(lit, &cursor, &part));
}

static void words(void)
{
    Token lit = literal("%w[ first\\ word\tsecond ]", TK_WORDS), word;
    size_t cursor = 0;
    assert(lex_word(lit, &cursor, &word));
    check_bytes(lit, word, "first word", 10);
    assert(lex_word(lit, &cursor, &word));
    check_bytes(lit, word, "second", 6);
    assert(!lex_word(lit, &cursor, &word));
}

static void heredocs(void)
{
    decoded("<<END\nx\nEND", TK_STRING, "x\n", 2);
    decoded("<<-'DOC'\n  hi\\n#{x}\n  DOC", TK_STRING, "  hi\\n#{x}\n", 11);
    decoded("<<~DOC\r\n    hi\r\n      bye\r\n  DOC", TK_STRING, "hi\n  bye\n", 9);
    decoded("<<~DOC\n\tA\n\t\tB\n  DOC", TK_STRING, "A\n\tB\n", 5);
    literal("<<DOC\nmissing\n", TK_ERROR);

    Token t = literal("<<~STR\n  hi #{1} there\n  x\nSTR", TK_STRING), part;
    size_t cursor = 0;
    assert(lex_segment(t, &cursor, &part));
    check_bytes(t, part, "hi ", 3);
    assert(lex_segment(t, &cursor, &part) && part.kind == TK_IDENT);
    assert(part.len == 1 && part.start[0] == '1');
    assert(lex_segment(t, &cursor, &part));
    check_bytes(t, part, " there\nx\n", 9);
    assert(!lex_segment(t, &cursor, &part));
}

static void interpolation(void)
{
    Token lit = literal("\"a#{f({1 => \"}\"})}#{2}#@x#$value#@@y b\"", TK_STRING), part;
    static const char *const raw[] = {"a", "f({1 => \"}\"})", "2", "@x", "$value", "@@y", " b"};
    size_t cursor = 0;
    for (size_t i = 0; i < sizeof raw / sizeof raw[0]; ++i) {
        assert(lex_segment(lit, &cursor, &part));
        assert(part.kind == (i == 0 || i == 6 ? TK_STRING : TK_IDENT));
        assert(part.len == strlen(raw[i]) && !memcmp(part.start, raw[i], part.len));
    }
    assert(!lex_segment(lit, &cursor, &part));
}

int main(void)
{
    decoded("'\\n\\'\\\\#{x}'", TK_STRING, "\\n'\\#{x}", 8);
    decoded("\"\\x41\\0\\n\\u{1F600}\"", TK_STRING, "A\0\n\xf0\x9f\x98\x80", 7);
    decoded("\"\\#{x}\"", TK_STRING, "#{x}", 4);
    decoded("\"\\cx\\M-n\\C-n\"", TK_STRING, "\x18\xee\x0e", 3);
    decoded("%q{a{b}\\n}", TK_STRING, "a{b}\\n", 6);
    decoded("%Q!a\\tb!", TK_STRING, "a\tb", 3);
    decoded(":ready?", TK_SYMBOL, "ready?", 6);
    decoded("?\\n", TK_STRING, "\n", 1);
    decoded("?\\u{10437}", TK_STRING, "\xf0\x90\x90\xb7", 4);
    decoded("?é", TK_STRING, "é", 2);
    decoded("\"#@\"", TK_STRING, "#@", 2);
    decoded(":\"two words\"", TK_SYMBOL, "two words", 9);
    words();
    literal("%i[first second]", TK_WORDS);
    literal("\"open", TK_ERROR);
    literal("\"#{1", TK_ERROR);
    literal("%q(unclosed", TK_ERROR);
    interpolation();
    heredocs();

    Token lit = literal("\"ab\"", TK_STRING), part;
    size_t cursor = 0, n = 0;
    const char *error = NULL;
    char buf[2] = {'?', '?'};
    assert(lex_segment(lit, &cursor, &part));
    assert(!lex_decode(lit, part, buf, 1, &n, &error));
    assert(error && buf[1] == '?');
    return 0;
}
