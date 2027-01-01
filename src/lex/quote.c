#include "private.h"
#include <string.h>

static TokenKind regex_flags(Lexer *l, const char **error) {
    bool invalid = false;
    for (;;) {
        int c = lx_peek(l, 0);
        if (!lx_alpha(c) || c == '_' || c >= 0x80) break;
        if (!strchr("eimnosux", lx_take(l))) invalid = true;
    }
    if (!invalid) return TK_REGEX;
    *error = "unknown regexp option";
    return TK_ERROR;
}

static TokenKind quote_quoted(Lexer *l, const char **error, unsigned depth,
                        TokenKind kind, bool interpolate) {
    int open = lx_take(l);
    int close = open;
    switch (open) {
        case '(': close = ')'; break;
        case '[': close = ']'; break;
        case '{': close = '}'; break;
        case '<': close = '>'; break;
    }

    /* Paired percent delimiters nest. Each level consumes at least one byte. */
    size_t nested = 0;
    while (l->pos < l->len) {
        int c = lx_peek(l, 0);
        if (c == close) {
            lx_take(l);
            if (!nested) return kind == TK_REGEX ? regex_flags(l, error) : kind;
            --nested;
        } else if (c == '\\') {
            lx_take(l);
            lx_take(l);
        } else if (interpolate && c == '#' && lx_peek(l, 1) == '{') {
            if (!lx_interpolation(l, error, depth)) return TK_ERROR;
        } else if (interpolate && c == '#' && lx_short_interpolation(l)) {
            continue;
        } else {
            if (c == open) ++nested;
            lx_take(l);
        }
    }
    *error = kind == TK_REGEX ? "unterminated regexp" : "unterminated string";
    return TK_ERROR;
}

TokenKind lx_quote(Lexer *l, const char **error, unsigned depth) {
    return quote_quoted(l, error, depth, TK_STRING, lx_peek(l, 0) == '"');
}

TokenKind lx_regex(Lexer *l, const char **error, unsigned depth) {
    return quote_quoted(l, error, depth, TK_REGEX, true);
}

TokenKind lx_percent(Lexer *l, const char **error, unsigned depth) {
    lx_take(l); /* % */
    TokenKind kind = TK_STRING;
    bool interpolate = true;
    int type = lx_peek(l, 0);
    if (type > 0 && strchr("qQwWiIsr", type)) {
        lx_take(l);
        interpolate = strchr("QWIr", type) != NULL;
        if (type == 'r') kind = TK_REGEX;
        else if (type == 's') kind = TK_SYMBOL;
        else if (type != 'q' && type != 'Q') kind = TK_WORDS;
    }
    int delim = lx_peek(l, 0);
    if (delim <= 0 || (delim != '_' && lx_alnum(delim))) {
        *error = "invalid percent literal delimiter";
        return TK_ERROR;
    }
    return quote_quoted(l, error, depth, kind, interpolate);
}
