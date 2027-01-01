#include "parser.h"
#include <stdio.h>
#include <stdlib.h>

static void integer(Parser *p, Token t) {
    int base = 10;
    if (t.len > 1 && t.start[0] == '0') {
        size_t prefix = 2;
        switch (t.start[1]) {
        case 'b': case 'B': base = 2; break;
        case 'o': case 'O': base = 8; break;
        case 'x': case 'X': base = 16; break;
        case 'd': case 'D': break;
        default: base = 8; prefix = 0; break;
        }
        t.start += prefix;
        t.len -= prefix;
    }
    Value v;
    if (rn_parse_integer(p->L, t.start, t.len, base, &v))
        rn_p_emit(p, OP_CONST, rn_p_constant(p, v), 0);
    else
        rn_p_syntax(p, "invalid integer literal");
}

/* Convert 1.23e4 as 123e2. This avoids depending on the host application's
 * decimal separator without changing its locale. The lexer has checked the
 * spelling and placement of digit separators. */
static void floating(Parser *p, Token t) {
    char small[96];
    const size_t size = t.len + 16; /* bounded by RN_SOURCE_MAX */
    char *s = size <= sizeof small ? small : rn_resize(p->L, NULL, 0, size);
    if (!s) {
        rn_p_syntax(p, "numeric literal allocation failed");
        return;
    }
    size_t n = 0, i = 0;
    int scale = 0, exponent = 0;
    bool fraction = false, negative = false;
    while (i < t.len) {
        char c = t.start[i++];
        if (c == 'e' || c == 'E') break;
        if (c == '.') fraction = true;
        else if (c != '_') {
            s[n++] = c;
            if (fraction) ++scale;
        }
    }
    for (; i < t.len; ++i) {
        char c = t.start[i];
        if (c == '-') negative = true;
        /* Exponents beyond the source length by thousands of digits
         * already imply overflow or underflow, regardless of scale. */
        else if (c >= '0' && c <= '9' && exponent < 10000000)
            exponent = exponent * 10 + (c - '0');
    }
    if (negative) exponent = -exponent;
    int written = snprintf(s + n, size - n, "e%d", exponent - scale);
    if (written <= 0 || (size_t)written >= size - n) {
        rn_p_syntax(p, "invalid floating-point exponent");
    } else {
        char *end;
        Value v = rn_float(strtod(s, &end));
        if (*end) rn_p_syntax(p, "invalid floating-point literal");
        else rn_p_emit(p, OP_CONST, rn_p_constant(p, v), 0);
    }
    if (s != small) rn_resize(p->L, s, size, 0);
}

static uint32_t text_constant(Parser *p, Token owner, Token segment, bool symbol) {
    String *s;
    if (owner.indent ||
        memchr(segment.start, '\\', segment.len) || memchr(segment.start, '\r', segment.len)) {
        /* Escapes and CRLF normalization never expand a segment. Decode
         * directly into its zero-terminated, heap-accounted destination. */
        s = rn_string_new(p->L, segment.len);
        if (!s) {
            rn_p_syntax(p, "string literal allocation failed");
            return 0;
        }
        const char *error;
        if (!lex_decode(owner, segment, s->data, segment.len, &s->len, &error)) {
            rn_p_syntax(p, error ? error : "invalid escape sequence");
            return 0;
        }
        rn_string_seal(s);
    } else {
        s = rn_string(p->L, segment.start, segment.len);
    }
    Value v = rn_obj(symbol ? RN_SYMBOL : RN_STRING, s);
    return rn_p_constant(p, v);
}

static void text(Parser *p, Token owner, Token segment, bool symbol) {
    rn_p_emit(p, OP_CONST, text_constant(p, owner, segment, symbol), 0);
}

/* Hash patterns need their keys before execution for duplicate checking
 * and deconstruct_keys. A dynamic label is valid only in an expression. */
bool rn_p_label_constant(Parser *p, Token key, uint32_t *index) {
    if (key.kind != TK_STRING) {
        *index = rn_p_name_const(p, key);
        return true;
    }
    size_t pos = 0;
    Token part, more;
    if (!lex_segment(key, &pos, &part)) part = (Token){.start = ""};
    else if (part.kind != TK_STRING || lex_segment(key, &pos, &more)) return false;
    *index = text_constant(p, key, part, true);
    return true;
}

/* Interpolation bodies share the enclosing source. Keep a single position
 * across words and segments so __LINE__ also works after embedded newlines. */
static void locate(Token *cursor, Token *source) {
    while (cursor->start < source->start) {
        if (*cursor->start++ == '\n') {
            ++cursor->line;
            cursor->column = 1;
        } else {
            ++cursor->column;
        }
    }
    source->line = cursor->line;
    source->column = cursor->column;
}

/* Compile a complete quoted literal or a single word in %W or %I.
 * An all-text symbol goes straight into the pool. Only interpolated
 * symbols need to be converted at run time. */
static void quoted(Parser *p, Token owner, Token t, bool symbol, Token *cursor) {
    bool (*next)(Token, size_t *, Token *) =
        owner.kind == TK_WORDS ? lex_word_segment : lex_segment;
    size_t pos = 0;
    Token part;
    if (!next(t, &pos, &part)) {
        text(p, owner, (Token){.start = ""}, symbol);
        return;
    }

    bool have_text = false;
    do {
        if (part.kind == TK_ERROR) {
            rn_p_syntax(p, part.error ? part.error : "invalid literal");
            return;
        }
        Token current = part;
        bool more = next(t, &pos, &part);
        if (current.kind == TK_IDENT) {
            if (!have_text) {
                text(p, owner, (Token){.start = ""}, false);
                have_text = true;
            }
            locate(cursor, &current);
            rn_p_interpolation(p, current);
            rn_p_send_name(p, "to_s", 0);
        } else if (!more && !have_text) {
            text(p, owner, current, symbol);
            return;
        } else {
            text(p, owner, current, false);
        }
        if (have_text) rn_p_emit(p, OP_ADD, 0, 0);
        have_text = true;
        if (!more) break;
    } while (!p->failed);
    if (symbol) rn_p_send_name(p, "to_sym", 0);
}

static void words(Parser *p, Token t) {
    const char type = t.start[1];
    bool symbol = type == 'i' || type == 'I';
    uint32_t count = 0;
    Token word;
    Token cursor = t;
    size_t pos = 0;
    while (!p->failed && lex_word(t, &pos, &word)) {
        if (word.kind == TK_ERROR) {
            rn_p_syntax(p, word.error ? word.error : "invalid word literal");
            return;
        }
        if (type == 'I' || type == 'W') quoted(p, t, word, symbol, &cursor);
        else text(p, t, word, symbol);
        ++count;
    }
    rn_p_emit(p, OP_ARRAY, count, 0);
}

void rn_p_literal(Parser *p, Token t) {
    switch (t.kind) {
    case TK_INT:
        integer(p, t);
        break;
    case TK_FLOAT:
        floating(p, t);
        break;
    case TK_WORDS:
        words(p, t);
        break;
    case TK_STRING: case TK_SYMBOL:
        quoted(p, t, t, t.kind == TK_SYMBOL, &t);
        break;
    default:
        rn_p_syntax(p, "unsupported literal");
        break;
    }
}
