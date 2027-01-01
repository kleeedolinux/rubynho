#include "private.h"
#include <string.h>

static bool at_end(const Lexer *l) {
    int c = lx_peek(l, 0);
    return c < 0 || c == '\n' || (c == '\r' && lx_peek(l, 1) == '\n');
}

static uint32_t horizontal(Lexer *l) {
    uint32_t width = 0;
    while (lx_peek(l, 0) == ' ' || lx_peek(l, 0) == '\t') {
        unsigned step = lx_take(l) == '\t' ? 8 - width % 8 : 1;
        width = step <= UINT32_MAX - width ? width + step : UINT32_MAX;
    }
    return width;
}

/* Accept a heredoc opener at the end of an expression line. Try the
 * header on a copy so a shift operator never consumes lookahead. */
bool lx_heredoc(Lexer *l, Token *t) {
    Lexer trial = *l;
    size_t opener = trial.pos;
    lx_take(&trial);
    lx_take(&trial);
    bool dedent = lx_match(&trial, '~');
    bool indented = dedent || lx_match(&trial, '-');
    int quote = lx_peek(&trial, 0);
    bool quoted = quote == '\'' || quote == '"';
    if (quoted) lx_take(&trial);
    else if (!lx_alpha(quote)) return false;
    size_t label = trial.pos;
    if (quoted) {
        while (!at_end(&trial) && lx_peek(&trial, 0) != quote) lx_take(&trial);
    } else {
        while (lx_alnum(lx_peek(&trial, 0))) lx_take(&trial);
    }
    size_t size = trial.pos - label;
    if (!size || (quoted && !lx_match(&trial, quote))) return false;
    horizontal(&trial);
    if (lx_match(&trial, '#'))
        while (!at_end(&trial)) lx_take(&trial);
    if (!at_end(&trial)) return false;
    lx_match(&trial, '\r');
    lx_match(&trial, '\n');
    *l = trial;

    size_t body = l->pos;
    uint32_t margin = UINT32_MAX;
    while (l->pos < l->len) {
        size_t start = l->pos;
        uint32_t width = indented ? horizontal(l) : 0;
        size_t text = l->pos;
        while (!at_end(l)) lx_take(l);
        if (l->pos - text == size && !memcmp(l->src + text, l->src + label, size)) {
            if (body - opener > UINT32_MAX || start - body > UINT32_MAX) {
                t->error = "heredoc too long";
                return true;
            }
            t->body_start = (uint32_t)(body - opener);
            t->body_len = (uint32_t)(start - body);
            t->indent = dedent && margin != UINT32_MAX ? margin : 0;
            t->raw = quote == '\'';
            return true;
        }
        if (l->pos > text && margin > width) margin = width;
        lx_match(l, '\r');
        lx_match(l, '\n');
    }
    t->error = "unterminated heredoc";
    return true;
}
