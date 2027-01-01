#include "private.h"

static bool word_space(int c) {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

bool lex_word(Token literal, size_t *cursor, Token *word) {
    if (!cursor || !word || !literal.start || literal.kind != TK_WORDS ||
        literal.len < 4 || *cursor >= literal.len - 1) return false;
    bool expand = literal.start[1] == 'W' || literal.start[1] == 'I';
    size_t offset = *cursor < 3 ? 3 : *cursor;
    Lexer l = {.src = literal.start, .len = literal.len - 1, .pos = offset,
               .line = literal.line, .column = offset > UINT32_MAX - literal.column
                   ? UINT32_MAX : literal.column + (uint32_t)offset};
    while (word_space(lx_peek(&l, 0))) lx_take(&l);
    size_t start = l.pos;
    *cursor = l.len;
    if (start == l.len) return false;
    *word = (Token){.kind = TK_STRING, .start = l.src + start,
                    .line = l.line, .column = l.column, .spaced = start > offset};
    while (l.pos < l.len && !word_space(lx_peek(&l, 0))) {
        if (lx_match(&l, '\\')) {
            int c = lx_take(&l);
            if (c == '\r') lx_match(&l, '\n');
            if (expand && c == 'u' && lx_match(&l, '{')) {
                /* Spaces between codepoints belong to the escape. */
                while (l.pos < l.len && lx_take(&l) != '}') {}
            }
        } else if (expand && lx_peek(&l, 0) == '#' && lx_peek(&l, 1) == '{') {
            if (!lx_interpolation(&l, &word->error, 0)) {
                word->kind = TK_ERROR;
                word->len = l.pos - start;
                return true;
            }
        } else if (expand && lx_short_interpolation(&l)) {
            continue;
        } else {
            lx_take(&l);
        }
    }
    word->len = l.pos - start;
    *cursor = l.pos;
    return true;
}
