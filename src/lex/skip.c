#include "private.h"

static bool skip_space(int c) {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

static bool newline_at(const Lexer *l, size_t offset) {
    int c = lx_peek(l, offset);
    return c == '\n' || (c == '\r' && lx_peek(l, offset + 1) == '\n');
}

static bool skip_prefix(const Lexer *l, const char *word) {
    for (size_t i = 0; word[i]; ++i) {
        if (lx_peek(l, i) != word[i]) return false;
    }
    return true;
}

static void skip_line(Lexer *l) {
    while (lx_peek(l, 0) >= 0 && !newline_at(l, 0)) lx_take(l);
}

static bool skip_document(Lexer *l) {
    while (l->pos < l->len) {
        bool end = skip_prefix(l, "=end") && (skip_space(lx_peek(l, 4)) || lx_peek(l, 4) < 0);
        skip_line(l);
        lx_match(l, '\r');
        lx_match(l, '\n');
        if (end) return true;
    }
    return false;
}

bool lx_skip(Lexer *l, const char **error) {
    size_t start = l->pos;
    if (l->pos == 0 && lx_peek(l, 0) == 0xef &&
        lx_peek(l, 1) == 0xbb && lx_peek(l, 2) == 0xbf) {
        l->pos = 3; /* UTF-8 BOM precedes column 1 */
    }
    for (;;) {
        int c = lx_peek(l, 0);
        if (skip_space(c) && !newline_at(l, 0)) {
            lx_take(l);
        } else if (c == '#') {
            skip_line(l);
        } else if (c == '\\' && newline_at(l, 1)) {
            lx_take(l);
            lx_match(l, '\r');
            lx_take(l);
        } else if (l->column == 1 && c == '=' && skip_prefix(l, "=begin") && skip_space(lx_peek(l, 6))) {
            if (!skip_document(l)) {
                *error = "embedded document meets end of file";
                break;
            }
        } else if (l->column == 1 && c == '_' && skip_prefix(l, "__END__") &&
                   (lx_peek(l, 7) < 0 || newline_at(l, 7))) {
            while (l->pos < l->len) lx_take(l);
        } else {
            break;
        }
    }
    return l->pos != start;
}
