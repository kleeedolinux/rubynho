#ifndef RN_LEX_H
#define RN_LEX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    TK_EOF, TK_ERROR, TK_NL, TK_SEMI, TK_COMMA,
    TK_IDENT, TK_CONST, TK_IVAR, TK_CVAR, TK_GVAR,
    TK_INT, TK_FLOAT, TK_STRING, TK_SYMBOL, TK_REGEX, TK_WORDS,
    TK_LPAREN, TK_RPAREN, TK_LBRACKET, TK_RBRACKET, TK_LBRACE, TK_RBRACE,
    TK_DOT, TK_DOT2, TK_DOT3, TK_SAFE_NAV, TK_COLON, TK_COLON2, TK_QUESTION,
    TK_ASSIGN, TK_OP_ASSIGN, TK_ARROW, TK_ASSOC,
    TK_PLUS, TK_MINUS, TK_STAR, TK_SLASH, TK_PERCENT, TK_POW, TK_SHL, TK_SHR,
    TK_AMP, TK_PIPE, TK_CARET, TK_TILDE, TK_BANG, TK_AND_AND, TK_OR_OR,
    TK_EQ, TK_EQ3, TK_NE, TK_LT, TK_GT, TK_LE, TK_GE, TK_CMP, TK_MATCH, TK_NMATCH,
    TK_IF, TK_ELSIF, TK_ELSE, TK_UNLESS, TK_THEN, TK_END, TK_WHILE, TK_UNTIL,
    TK_FOR, TK_IN, TK_DO, TK_BREAK, TK_NEXT, TK_REDO, TK_RETURN, TK_YIELD,
    TK_DEF, TK_CLASS, TK_MODULE, TK_SELF, TK_SUPER, TK_NIL, TK_TRUE, TK_FALSE,
    TK_BEGIN, TK_RESCUE, TK_ENSURE, TK_RETRY, TK_CASE, TK_WHEN, TK_AND, TK_OR,
    TK_NOT, TK_ALIAS, TK_UNDEF, TK_DEFINED, TK_FILE, TK_LINE, TK_ENCODING,
    TK_PREEXE, TK_POSTEXE, TK_COUNT
} TokenKind;

typedef struct {
    const char *start;      /* entire source spelling, including quotes */
    const char *error;      /* static or NULL */
    size_t len;
    uint32_t line, column;  /* 1-based byte positions */
    TokenKind kind;
    bool spaced;            /* preceded by spaces/comments */
    bool raw;               /* single-quoted heredoc */
    uint32_t body_start, body_len, indent; /* zero for ordinary literals */
} Token;

typedef struct {
    const char *src;
    size_t len, pos;
    uint32_t line, column;
    TokenKind prev;
    bool expr_begin;
} Lexer;

void lex_init(Lexer *l, const char *src, size_t len);
Token lex_next(Lexer *l);
size_t lex_identifier_length(const char *src, size_t len);
bool lex_local_name(const char *src, size_t len);
const char *lex_name(TokenKind kind);

/* Start with cursor = 0. Tokens retain pointers into the original source.
 * Segments are raw TK_STRING spans, TK_IDENT Ruby interpolation bodies,
 * or TK_ERROR on failure. False indicates end of input. */
bool lex_segment(Token literal, size_t *cursor, Token *out);
bool lex_word(Token literal, size_t *cursor, Token *word);
bool lex_word_segment(Token word, size_t *cursor, Token *out);

/* Decode a segment or word using the enclosing literal's escape rules.
 * Size the output buffer to segment.len. No terminator is written. */
bool lex_decode(Token literal, Token segment, char *dst, size_t cap,
                size_t *written, const char **error);

#endif
