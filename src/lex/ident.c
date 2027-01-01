#include "private.h"
#include <string.h>

static TokenKind keyword(const char *s, size_t n)
{
#define WORD(text, kind) if (n == sizeof(text) - 1 && memcmp(s, text, sizeof(text) - 1) == 0) return TK_##kind
    WORD("if", IF);
    WORD("elsif", ELSIF);
    WORD("else", ELSE);
    WORD("unless", UNLESS);
    WORD("then", THEN);
    WORD("end", END);
    WORD("while", WHILE);
    WORD("until", UNTIL);
    WORD("for", FOR);
    WORD("in", IN);
    WORD("do", DO);
    WORD("break", BREAK);
    WORD("next", NEXT);
    WORD("redo", REDO);
    WORD("return", RETURN);
    WORD("yield", YIELD);
    WORD("def", DEF);
    WORD("class", CLASS);
    WORD("module", MODULE);
    WORD("self", SELF);
    WORD("super", SUPER);
    WORD("nil", NIL);
    WORD("true", TRUE);
    WORD("false", FALSE);
    WORD("begin", BEGIN);
    WORD("rescue", RESCUE);
    WORD("ensure", ENSURE);
    WORD("retry", RETRY);
    WORD("case", CASE);
    WORD("when", WHEN);
    WORD("and", AND);
    WORD("or", OR);
    WORD("not", NOT);
    WORD("alias", ALIAS);
    WORD("undef", UNDEF);
    WORD("defined?", DEFINED);
    WORD("__FILE__", FILE);
    WORD("__LINE__", LINE);
    WORD("__ENCODING__", ENCODING);
    WORD("BEGIN", PREEXE);
    WORD("END", POSTEXE);
#undef WORD
    return TK_IDENT;
}

/* Check UTF-8 scalar validity without consulting the process locale. */
bool lx_take_character(Lexer *l)
{
    int first = lx_take(l);
    if (first < 0x80) return first >= 0;
    if (first < 0xc2 || first > 0xf4) return false;
    int second = lx_peek(l, 0);
    if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0) ||
        (first == 0xf0 && second < 0x90) || (first == 0xf4 && second >= 0x90))
        return false;
    unsigned remaining = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
    for (; remaining > 0; --remaining) {
        int c = lx_peek(l, 0);
        if (c < 0x80 || c > 0xbf) return false;
        lx_take(l);
    }
    return true;
}

/* Reflection needs only the identifier prefix, even in hosts that
 * never compile source. Keep this path independent of token scanning. */
size_t lex_identifier_length(const char *src, size_t len)
{
    if (!src || !len) return 0;
    Lexer l = {.src = src, .len = len};
    if (!lx_alpha(lx_peek(&l, 0))) return 0;
    do {
        if (!lx_take_character(&l)) return 0;
    } while (lx_alnum(lx_peek(&l, 0)));
    return l.pos;
}

/* Shorthand pattern keys may spell keywords but cannot be constants,
 * methods with trailing punctuation, or multiple tokens. */
bool lex_local_name(const char *src, size_t len)
{
    return len && lex_identifier_length(src, len) == len &&
           !(src[0] >= 'A' && src[0] <= 'Z');
}

static TokenKind global(Lexer *l, const char **error)
{
    int c = lx_peek(l, 0);
    if (c > 0 && c < 0x80 && strchr("~*$?!@/\\;,.=:<>\"&`'+", c)) {
        lx_take(l);
        return TK_GVAR;
    }
    if (lx_match(l, '0')) {
        if (!lx_alnum(lx_peek(l, 0))) return TK_GVAR;
    } else if (lx_digit(c)) {
        do { lx_take(l); } while (lx_digit(lx_peek(l, 0)));
        return TK_GVAR;
    } else if (lx_match(l, '-') && lx_alnum(lx_peek(l, 0))) {
        if (lx_take_character(l)) return TK_GVAR;
    }
    *error = "invalid global variable name";
    return TK_ERROR;
}

TokenKind lx_ident(Lexer *l, const char **error)
{
    size_t start = l->pos;
    TokenKind kind = TK_IDENT;
    if (lx_match(l, '@')) {
        kind = lx_match(l, '@') ? TK_CVAR : TK_IVAR;
        if (!lx_alpha(lx_peek(l, 0))) {
            *error = "invalid instance or class variable name";
            return TK_ERROR;
        }
    } else if (lx_match(l, '$')) {
        if (!lx_alpha(lx_peek(l, 0))) return global(l, error);
        kind = TK_GVAR;
    }

    do {
        if (!lx_take_character(l)) {
            *error = "invalid UTF-8 in identifier";
            return TK_ERROR;
        }
    } while (lx_alnum(lx_peek(l, 0)));
    if (kind != TK_IDENT) return kind;

    int next = lx_peek(l, 0);
    bool suffix = (next == '?' || next == '!') && lx_peek(l, 1) != '=';
    if (suffix) lx_take(l);
    if (l->prev != TK_DOT && l->prev != TK_SAFE_NAV && l->prev != TK_COLON2)
        kind = keyword(l->src + start, l->pos - start);
    if (kind == TK_IDENT && !suffix && l->src[start] >= 'A' && l->src[start] <= 'Z')
        return TK_CONST;
    return kind;
}

/* Invalid shorthand, e.g. "#@", is ordinary string content. */
bool lx_short_interpolation(Lexer *l) {
    if (lx_peek(l, 0) != '#' || (lx_peek(l, 1) != '@' && lx_peek(l, 1) != '$'))
        return false;
    Lexer trial = *l;
    lx_take(&trial);
    const char *error = NULL;
    if (lx_ident(&trial, &error) == TK_ERROR) return false;
    *l = trial;
    return true;
}
