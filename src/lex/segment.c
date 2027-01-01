#include "private.h"

static bool segment(Token t, size_t *cursor, Token *out, size_t start, size_t end,
                    bool expand) {
    size_t pos = *cursor < start ? start : *cursor;
    if (pos >= end) return false;
    Lexer l = {.src = t.start, .len = end, .pos = pos, .line = t.line,
               .column = pos > UINT32_MAX - t.column ? UINT32_MAX : t.column + (uint32_t)pos};
    *out = (Token){.kind = TK_STRING, .start = l.src + pos, .line = l.line, .column = l.column};
    while (l.pos < end) {
        if (expand && lx_peek(&l, 0) == '#') {
            Lexer trial = l;
            if (lx_short_interpolation(&trial)) {
                if (l.pos != pos) break;
                out->kind = TK_IDENT;
                ++out->start;
                if (out->column < UINT32_MAX) ++out->column;
                out->len = trial.pos - pos - 1;
                *cursor = trial.pos;
                return true;
            }
        }
        if (expand && lx_peek(&l, 0) == '#' && lx_peek(&l, 1) == '{') {
            if (l.pos != pos) break;
            if (!lx_interpolation(&l, &out->error, 0)) {
                out->kind = TK_ERROR;
                out->len = l.pos - pos;
                *cursor = end;
                return true;
            }
            out->kind = TK_IDENT;
            out->start += 2;
            if (out->column <= UINT32_MAX - 2) out->column += 2;
            out->len = l.pos - pos - 3;
            *cursor = l.pos;
            return true;
        }
        if (lx_take(&l) == '\\') lx_take(&l);
    }
    out->len = l.pos - pos;
    *cursor = l.pos;
    return true;
}

bool lex_segment(Token literal, size_t *cursor, Token *out) {
    if (!literal.start || !cursor || !out || literal.len < 2) return false;
    if (literal.body_start) {
        if (literal.body_start > literal.len ||
            literal.body_len > literal.len - literal.body_start) return false;
        return segment(literal, cursor, out, literal.body_start,
                       (size_t)literal.body_start + literal.body_len, !literal.raw);
    }
    size_t start = literal.start[0] == ':' ? 1 : 0;
    int c = (unsigned char)literal.start[start];
    size_t end = literal.len;
    bool expand = false;
    if (c == '\'' || c == '"') {
        ++start;
        --end;
        expand = c == '"';
    } else if (!start && c == '?') {
        ++start;
    } else if (!start && c == '%') {
        char type = literal.start[1];
        expand = type != 'q' && type != 's';
        start = (type == 'q' || type == 's' || type == 'Q') ? 3 : 2;
        --end;
    }
    return segment(literal, cursor, out, start, end, expand);
}

bool lex_word_segment(Token word, size_t *cursor, Token *out) {
    if (!word.start || !cursor || !out) return false;
    return segment(word, cursor, out, 0, word.len, true);
}
