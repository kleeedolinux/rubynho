#include "lex/lex.h"

#include <assert.h>
#include <string.h>

static void check(const char *source, const TokenKind *expected) {
    Lexer lexer;
    lex_init(&lexer, source, strlen(source));
    for (;;) {
        size_t before = lexer.pos;
        Token token = lex_next(&lexer);
        assert(token.kind == *expected);
        assert(!token.error && lexer.pos <= lexer.len);
        if (*expected++ == TK_EOF) break;
        assert(lexer.pos > before && token.len > 0);
        assert(token.start + token.len == source + lexer.pos);
    }
}

#define CHECK(source, ...) check(source, (const TokenKind[]){__VA_ARGS__, TK_EOF})

static void locations(void) {
    const char source[] = "x # note\r\n=begin\nhidden\n=end\n  y\\\n + 1";
    Lexer lexer;
    lex_init(&lexer, source, sizeof(source) - 1);
    Token x = lex_next(&lexer);
    assert(x.kind == TK_IDENT && x.line == 1 && x.column == 1 && !x.spaced);
    Token newline = lex_next(&lexer);
    assert(newline.kind == TK_NL && newline.line == 1);
    Token y = lex_next(&lexer);
    assert(y.kind == TK_IDENT && y.line == 5 && y.column == 3 && y.spaced);
    Token plus = lex_next(&lexer);
    assert(plus.kind == TK_PLUS && plus.line == 6 && plus.column == 2 && plus.spaced);
    assert(lex_next(&lexer).kind == TK_INT);
    assert(lex_next(&lexer).kind == TK_EOF);
}

static void malformed(void) {
    const char *bad[] = {"@", "@@1", "$", "0x", "0b2", "09", "1__", "1e-", "\xc0\x80",
                         "\xed\xa0\x80", "\xf4\x90\x80\x80", "=begin\nmissing end"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i) {
        Lexer lexer;
        lex_init(&lexer, bad[i], strlen(bad[i]));
        Token token = lex_next(&lexer);
        assert(token.kind == TK_ERROR && token.error && *token.error);
        assert(lexer.pos > 0 && lexer.pos <= lexer.len);
    }
}

int main(void) {
    CHECK("class C < Base\n def ok?(x)\n @x = x unless x.nil?\n end\nend",
          TK_CLASS, TK_CONST, TK_LT, TK_CONST, TK_NL, TK_DEF, TK_IDENT, TK_LPAREN,
          TK_IDENT, TK_RPAREN, TK_NL, TK_IVAR, TK_ASSIGN, TK_IDENT, TK_UNLESS,
          TK_IDENT, TK_DOT, TK_IDENT, TK_NL, TK_END, TK_NL, TK_END);
    CHECK("a!=b; a!; obj&.class; A::B; café; @@x; $foo; $1; $!",
          TK_IDENT, TK_NE, TK_IDENT, TK_SEMI, TK_IDENT, TK_SEMI, TK_IDENT,
          TK_SAFE_NAV, TK_IDENT, TK_SEMI, TK_CONST, TK_COLON2, TK_CONST, TK_SEMI,
          TK_IDENT, TK_SEMI, TK_CVAR, TK_SEMI, TK_GVAR, TK_SEMI, TK_GVAR,
          TK_SEMI, TK_GVAR);
    CHECK("0xff 0B101 0o7 0d10 077 1_000 1.2e+3 2E-4 0.2",
          TK_INT, TK_INT, TK_INT, TK_INT, TK_INT, TK_INT, TK_FLOAT, TK_FLOAT, TK_FLOAT);
    CHECK("1..2; 3...4; 5.times", TK_INT, TK_DOT2, TK_INT, TK_SEMI, TK_INT,
          TK_DOT3, TK_INT, TK_SEMI, TK_INT, TK_DOT, TK_IDENT);
    CHECK("a <<= b ** 2; a ||= b && c; a <=> b; a === b; x / y % 2",
          TK_IDENT, TK_OP_ASSIGN, TK_IDENT, TK_POW, TK_INT, TK_SEMI,
          TK_IDENT, TK_OP_ASSIGN, TK_IDENT, TK_AND_AND, TK_IDENT, TK_SEMI,
          TK_IDENT, TK_CMP, TK_IDENT, TK_SEMI, TK_IDENT, TK_EQ3, TK_IDENT, TK_SEMI,
          TK_IDENT, TK_SLASH, TK_IDENT, TK_PERCENT, TK_INT);
    CHECK("\xef\xbb\xbf" "nil\n__END__\nnot code", TK_NIL, TK_NL);
    CHECK("{if:1, name: :x, y:nil}", TK_LBRACE, TK_IDENT, TK_COLON, TK_INT,
          TK_COMMA, TK_IDENT, TK_COLON, TK_SYMBOL, TK_COMMA, TK_IDENT,
          TK_COLON, TK_NIL, TK_RBRACE);
    CHECK("x = <<~TXT\n  value\nTXT\nputs x", TK_IDENT, TK_ASSIGN, TK_STRING,
          TK_NL, TK_IDENT, TK_IDENT);
    CHECK("n << 2; n <<= 2; n<<k", TK_IDENT, TK_SHL, TK_INT, TK_SEMI,
          TK_IDENT, TK_OP_ASSIGN, TK_INT, TK_SEMI, TK_IDENT, TK_SHL, TK_IDENT);
    CHECK("ready ? ?a : ?b", TK_IDENT, TK_QUESTION, TK_STRING, TK_COLON, TK_STRING);
    CHECK("re = /a\\/b/i; arr.map(&:+)", TK_IDENT, TK_ASSIGN, TK_REGEX,
          TK_SEMI, TK_IDENT, TK_DOT, TK_IDENT, TK_LPAREN, TK_AMP, TK_SYMBOL, TK_RPAREN);
    locations();
    malformed();
    return 0;
}
