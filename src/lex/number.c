#include "private.h"

static bool in_base(int c, int base) {
    if (lx_digit(c)) return c - '0' < base;
    return base == 16 && ((c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'));
}

/* Each underscore must separate two digits in this part of the literal. */
static bool digits(Lexer *l, int base, const char **error) {
    if (!in_base(lx_peek(l, 0), base)) {
        *error = "expected a digit in numeric literal";
        return false;
    }
    do {
        lx_take(l);
        if (lx_match(l, '_') && !in_base(lx_peek(l, 0), base)) {
            *error = "misplaced underscore in numeric literal";
            return false;
        }
    } while (in_base(lx_peek(l, 0), base));
    if (lx_digit(lx_peek(l, 0))) {
        *error = "digit out of range for integer base";
        return false;
    }
    return true;
}

TokenKind lx_number(Lexer *l, const char **error) {
    int base = 10;
    bool prefixed = false;
    if (lx_peek(l, 0) == '0') {
        int c = lx_peek(l, 1);
        prefixed = true;
        switch (c) {
        case 'x': case 'X': base = 16; break;
        case 'b': case 'B': base = 2; break;
        case 'o': case 'O': base = 8; break;
        case 'd': case 'D': base = 10; break;
        default: prefixed = false; break;
        }
        if (prefixed) {
            lx_take(l);
            lx_take(l);
        } else if (lx_digit(c) || c == '_') {
            base = 8;
        }
    }
    if (!digits(l, base, error)) return TK_ERROR;

    bool fraction = lx_peek(l, 0) == '.' && lx_digit(lx_peek(l, 1));
    if (prefixed || base != 10) {
        if (!fraction) return TK_INT;
        *error = "unexpected fraction after integer literal";
        return TK_ERROR;
    }
    if (fraction) {
        lx_take(l);
        if (!digits(l, 10, error)) return TK_ERROR;
    }
    int c = lx_peek(l, 0);
    /* Leave adjacent keywords, as in "if x; 1end", to the identifier lexer. */
    if ((c == 'e' || c == 'E') &&
        (!lx_alpha(lx_peek(l, 1)) || lx_peek(l, 1) == '_')) {
        lx_take(l);
        if (!lx_match(l, '+')) lx_match(l, '-');
        if (!digits(l, 10, error)) return TK_ERROR;
        return TK_FLOAT;
    }
    return fraction ? TK_FLOAT : TK_INT;
}
