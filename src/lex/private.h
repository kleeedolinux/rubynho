#ifndef RN_LEX_PRIVATE_H
#define RN_LEX_PRIVATE_H
#include "lex.h"

static inline int lx_peek(const Lexer *l, size_t n) {
    return n < l->len - l->pos ? (unsigned char)l->src[l->pos + n] : -1;
}

static inline bool lx_digit(int c) { return c >= '0' && c <= '9'; }
static inline bool lx_alpha(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
}
static inline bool lx_alnum(int c) { return lx_alpha(c) || lx_digit(c); }

static inline int lx_take(Lexer *l) {
    int c = lx_peek(l, 0);
    if (c < 0) return c;
    ++l->pos;
    if (c == '\n') {
        if (l->line < UINT32_MAX) ++l->line;
        l->column = 1;
    } else if (l->column < UINT32_MAX) ++l->column;
    return c;
}

static inline bool lx_match(Lexer *l, int c) {
    if (lx_peek(l, 0) != c) return false;
    lx_take(l);
    return true;
}

TokenKind lx_ident(Lexer *l, const char **error);
bool lx_take_character(Lexer *l);
TokenKind lx_character(Lexer *l, const char **error);
bool lx_short_interpolation(Lexer *l);
TokenKind lx_number(Lexer *l, const char **error);
TokenKind lx_operator(Lexer *l, const char **error);
bool lx_heredoc(Lexer *l, Token *t);
TokenKind lx_quote(Lexer *l, const char **error, unsigned depth);
TokenKind lx_percent(Lexer *l, const char **error, unsigned depth);
TokenKind lx_regex(Lexer *l, const char **error, unsigned depth);
bool lx_interpolation(Lexer *l, const char **error, unsigned depth);
bool lx_skip(Lexer *l, const char **error);

#endif
