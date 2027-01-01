#include "private.h"
#include <string.h>

void lex_init(Lexer *l, const char *src, size_t len) {
    *l = (Lexer){.src = src ? src : "", .len = src ? len : 0,
                 .line = 1, .column = 1, .expr_begin = true};
}

/* Ruby distinguishes e.g. /regexp/ from division by lexical context.
 * Keep the context copyable so parser lookahead has no side effects. */
static bool starts_expression(TokenKind k) {
    switch (k) {
    case TK_IDENT: case TK_CONST: case TK_IVAR: case TK_CVAR: case TK_GVAR:
    case TK_INT: case TK_FLOAT: case TK_STRING: case TK_SYMBOL: case TK_REGEX:
    case TK_WORDS: case TK_RPAREN: case TK_RBRACKET: case TK_RBRACE:
    case TK_DOT: case TK_SAFE_NAV: case TK_COLON2: case TK_DEF:
    case TK_NIL: case TK_TRUE: case TK_FALSE: case TK_SELF: case TK_END:
    case TK_FILE: case TK_LINE: case TK_ENCODING:
        return false;
    default:
        return true;
    }
}

static bool in_set(int c, const char *chars) {
    return c > 0 && c < 128 && strchr(chars, c) != NULL;
}

static TokenKind symbol(Lexer *l, const char **error, unsigned depth) {
    lx_take(l);
    int c = lx_peek(l, 0);
    if (lx_alpha(c) || c == '@' || c == '$') {
        if (lx_ident(l, error) == TK_ERROR) return TK_ERROR;
        if (lx_alpha(c) && lx_peek(l, 0) == '=' && !in_set(lx_peek(l, 1), "=>~"))
            lx_take(l);
    } else if (c == '\'' || c == '"') {
        if (lx_quote(l, error, depth) == TK_ERROR) return TK_ERROR;
    } else if (c == '[' && lx_peek(l, 1) == ']') {
        lx_take(l);
        lx_take(l);
        lx_match(l, '=');
    } else if (in_set(c, "+-*/%&|^~!<>") ||
               (c == '=' && in_set(lx_peek(l, 1), "=~"))) {
        lx_operator(l, error);
        if (in_set(c, "+-~!")) lx_match(l, '@');
    } else {
        return TK_COLON;
    }
    return TK_SYMBOL;
}

static TokenKind scan(Lexer *l, bool spaced, const char **error, unsigned depth) {
    int c = lx_peek(l, 0);
    int next = lx_peek(l, 1);
    if (c < 0) return TK_EOF;
    if (c == '\n' || (c == '\r' && next == '\n')) {
        lx_match(l, '\r');
        lx_take(l);
        return TK_NL;
    }
    if (lx_digit(c)) return lx_number(l, error);
    if (lx_alpha(c) || c == '@' || c == '$') {
        TokenKind k = lx_ident(l, error);
        if (k >= TK_IF && lx_peek(l, 0) == ':' && lx_peek(l, 1) != ':')
            return TK_IDENT;
        return k;
    }
    if (c == '\'' || c == '"') return lx_quote(l, error, depth);
    bool arg = spaced && l->prev == TK_IDENT;
    if (c == '?' && (l->expr_begin || arg) && next > 0 &&
        !in_set(next, " \t\v\f\r\n") &&
        !(next < 128 && lx_alnum(next) && lx_alnum(lx_peek(l, 2))))
        return lx_character(l, error);
    if ((l->expr_begin || arg) && c == ':' && next != ':')
        return symbol(l, error, depth);
    if (c == '%' && (l->expr_begin || (arg && in_set(next, "qQwWiIsr"))))
        return lx_percent(l, error, depth);
    if (c == '/' && l->expr_begin) return lx_regex(l, error, depth);
    if (next == '@' && in_set(c, "+-") &&
        (l->prev == TK_DEF || l->prev == TK_DOT || l->prev == TK_SAFE_NAV)) {
        lx_take(l);
        lx_take(l);
        return c == '+' ? TK_PLUS : TK_MINUS;
    }
    return lx_operator(l, error);
}

static Token next_token(Lexer *l, unsigned depth) {
    const char *error = NULL;
    size_t pos = l->pos;
    uint32_t line = l->line, column = l->column;
    bool spaced = lx_skip(l, &error);
    if (error)
        return (Token){.kind = TK_ERROR, .start = l->src + pos, .len = l->pos - pos,
                       .line = line, .column = column, .spaced = spaced, .error = error};
    pos = l->pos;
    Token t = {.start = l->src + pos, .line = l->line, .column = l->column, .spaced = spaced};
    if (lx_peek(l, 0) == '<' && lx_peek(l, 1) == '<' &&
        (l->expr_begin || (spaced && l->prev == TK_IDENT)) && lx_heredoc(l, &t))
        t.kind = t.error ? TK_ERROR : TK_STRING;
    else
        t.kind = scan(l, spaced, &t.error, depth);
    t.len = l->pos - pos;
    l->prev = t.kind;
    l->expr_begin = starts_expression(t.kind);
    return t;
}

Token lex_next(Lexer *l) {
    return next_token(l, 0);
}

/* Match braces by token, so a brace in a comment, nested string or
 * regular expression cannot end the surrounding interpolation. */
bool lx_interpolation(Lexer *l, const char **error, unsigned depth) {
    if (depth >= 32) {
        *error = "interpolation nesting too deep";
        return false;
    }
    lx_take(l);
    lx_take(l);
    TokenKind prev = l->prev;
    bool expr_begin = l->expr_begin;
    l->prev = TK_EOF;
    l->expr_begin = true;
    size_t braces = 1;
    while (braces) {
        Token t = next_token(l, depth + 1);
        if (t.kind == TK_ERROR || t.kind == TK_EOF) {
            *error = t.error ? t.error : "unterminated interpolation";
            return false;
        }
        if (t.kind == TK_LBRACE) ++braces;
        if (t.kind == TK_RBRACE) --braces;
    }
    l->prev = prev;
    l->expr_begin = expr_begin;
    return true;
}
