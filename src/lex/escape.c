#include "private.h"

typedef struct {
    unsigned char *dst;
    size_t cap, used;
    const char *error;
} Output;

static bool escape_fail(Output *out, const char *error) {
    out->error = error;
    return false;
}

static bool put(Output *out, unsigned byte) {
    if (out->used == out->cap) return escape_fail(out, "string decode buffer too small");
    out->dst[out->used++] = (unsigned char)byte;
    return true;
}

static int hex(int c) {
    if (lx_digit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Encode a Unicode scalar without overlong sequences or surrogate halves. */
static bool scalar(Output *out, uint32_t cp) {
    if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
        return escape_fail(out, "invalid Unicode codepoint");
    if (cp < 0x80) return put(out, cp);
    if (cp >= 0x10000) {
        if (!put(out, 0xf0 | (cp >> 18)) ||
            !put(out, 0x80 | ((cp >> 12) & 63))) return false;
    } else if (cp >= 0x800 && !put(out, 0xe0 | (cp >> 12))) return false;
    return put(out, cp < 0x800 ? 0xc0 | (cp >> 6) : 0x80 | ((cp >> 6) & 63))
        && put(out, 0x80 | (cp & 63));
}

static bool unicode(Lexer *in, Output *out) {
    bool braced = lx_match(in, '{');
    for (;;) {
        if (braced) {
            while (lx_match(in, ' ') || lx_match(in, '\t')) {}
            if (lx_match(in, '}')) return true;
        }
        uint32_t cp = 0;
        unsigned n = 0;
        while (n < (braced ? 6u : 4u)) {
            int digit = hex(lx_peek(in, 0));
            if (digit < 0) break;
            cp = cp * 16 + (uint32_t)digit;
            lx_take(in);
            ++n;
        }
        if (!n || (!braced && n != 4)) return escape_fail(out, "invalid Unicode escape");
        if (!scalar(out, cp)) return false;
        if (!braced || lx_match(in, '}')) return true;
        if (!lx_match(in, ' ') && !lx_match(in, '\t'))
            return escape_fail(out, "invalid Unicode escape");
    }
}

/* \M- and \C- can nest, each at most once. */
static bool escaped_byte(Lexer *in, Output *out, int c) {
    bool control = false, meta = false;
    while (c == 'M' || c == 'C' || c == 'c') {
        bool *flag = c == 'M' ? &meta : &control;
        if (*flag || (c != 'c' && !lx_match(in, '-')))
            return escape_fail(out, "invalid control or meta escape");
        *flag = true;
        c = lx_take(in);
        if (c < 0 || c >= 0x80) return escape_fail(out, "invalid control or meta byte");
        if (c != '\\') {
            if (c == '?' && flag == &control) c = 0x7f;
            else if (control) c &= 31;
            return put(out, (unsigned)(meta ? c | 128 : c));
        }
        c = lx_take(in);
        if (c < 0 || c >= 0x80 || c == 'u') return escape_fail(out, "invalid byte escape");
    }
    switch (c) {
    case 'a': c = '\a'; break;
    case 'b': c = '\b'; break;
    case 'e': c = 27; break;
    case 'f': c = '\f'; break;
    case 'n': c = '\n'; break;
    case 'r': c = '\r'; break;
    case 's': c = ' '; break;
    case 't': c = '\t'; break;
    case 'v': c = '\v'; break;
    case 'x':
        c = hex(lx_take(in));
        if (c < 0) return escape_fail(out, "invalid hex escape");
        if (hex(lx_peek(in, 0)) >= 0) c = c * 16 + hex(lx_take(in));
        break;
    default:
        if (c >= '0' && c <= '7') {
            c -= '0';
            for (unsigned i = 0; i < 2; ++i) {
                int digit = lx_peek(in, 0);
                if (digit < '0' || digit > '7') break;
                c = c * 8 + lx_take(in) - '0';
            }
        }
    }
    if (control) c &= 0x9f;
    if (meta) c |= 128;
    return put(out, (unsigned)c);
}

static int take_normalized(Lexer *in) {
    int c = lx_take(in);
    return c == '\r' && lx_match(in, '\n') ? '\n' : c;
}

/* Character literal escapes follow the double-quoted string grammar.
 * Parse exactly one escape so that the next token remains untouched. */
TokenKind lx_character(Lexer *l, const char **error) {
    lx_take(l);
    if (lx_match(l, '\\') && lx_peek(l, 0) < 0x80) {
        int c = lx_take(l);
        if (c < 0) {
            *error = "incomplete character escape";
            return TK_ERROR;
        }
        if (c == 'u' && lx_match(l, '{')) {
            while (l->pos < l->len && lx_peek(l, 0) != '}') lx_take(l);
            if (lx_match(l, '}')) return TK_STRING;
            *error = "unterminated Unicode escape";
            return TK_ERROR;
        }
        unsigned char bytes[4];
        Output out = {.dst = bytes, .cap = sizeof bytes};
        if (c == 'u' ? unicode(l, &out) : escaped_byte(l, &out, c)) return TK_STRING;
        *error = out.error;
        return TK_ERROR;
    }
    if (lx_take_character(l)) return TK_STRING;
    *error = "invalid UTF-8 in character literal";
    return TK_ERROR;
}

static bool decode(Token literal, Lexer *in, Output *out) {
    Lexer head = {.src = literal.start, .len = literal.len};
    lx_match(&head, ':');
    int open = lx_take(&head);
    bool words = literal.kind == TK_WORDS;
    bool single = open == '\'';
    if (open == '%') {
        int type = lx_peek(&head, 0);
        single = type == 'q' || type == 'w' || type == 'i' || type == 's';
        if (lx_alpha(type) && type != '_') lx_take(&head);
        open = lx_take(&head);
        words = type == 'w' || type == 'W' || type == 'i' || type == 'I';
    }
    int close = literal.len ? (unsigned char)literal.start[literal.len - 1] : -1;
    bool first_line = literal.body_start && literal.body_start <= literal.len &&
                      in->src == literal.start + literal.body_start;
    while (in->pos < in->len) {
        if (literal.indent && (in->pos ? in->src[in->pos - 1] == '\n' : first_line)) {
            uint32_t width = 0;
            while (width < literal.indent) {
                int ws = lx_peek(in, 0);
                if (ws != ' ' && ws != '\t') break;
                unsigned step = ws == '\t' ? 8 - width % 8 : 1;
                if (step > literal.indent - width) break;
                width += step;
                lx_take(in);
            }
            if (in->pos == in->len) break;
        }
        int c = take_normalized(in);
        if (c == '\\' && !literal.raw) {
            c = take_normalized(in);
            if (c < 0) return escape_fail(out, "incomplete escape");
            bool space = c == ' ' || (c >= '\t' && c <= '\r');
            if (single) {
                if (c != '\\' && c != open && c != close && !(words && space)
                    && !put(out, '\\')) return false;
            } else if (c == '\n' && !words) {
                continue;
            } else {
                if (c == 'u' ? !unicode(in, out) : !escaped_byte(in, out, c)) return false;
                continue;
            }
        }
        if (!put(out, (unsigned)c)) return false;
    }
    return true;
}

bool lex_decode(Token literal, Token segment, char *dst, size_t cap, size_t *written,
                const char **error) {
    Lexer in = {.src = segment.start, .len = segment.len};
    Output out = {.dst = (unsigned char *)dst, .cap = dst ? cap : 0};
    bool ok = decode(literal, &in, &out);
    if (written) *written = ok ? out.used : 0;
    if (error) *error = out.error;
    return ok;
}
