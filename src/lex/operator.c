#include "private.h"

static TokenKind assignable(Lexer *l, TokenKind op) {
    return lx_match(l, '=') ? TK_OP_ASSIGN : op;
}

TokenKind lx_operator(Lexer *l, const char **error) {
    switch (lx_take(l)) {
    case -1:  return TK_EOF;
    case ';': return TK_SEMI;
    case ',': return TK_COMMA;
    case '(': return TK_LPAREN;
    case ')': return TK_RPAREN;
    case '[': return TK_LBRACKET;
    case ']': return TK_RBRACKET;
    case '{': return TK_LBRACE;
    case '}': return TK_RBRACE;
    case '?': return TK_QUESTION;
    case '~': return TK_TILDE;
    case ':': return lx_match(l, ':') ? TK_COLON2 : TK_COLON;
    case '.':
        if (!lx_match(l, '.')) return TK_DOT;
        return lx_match(l, '.') ? TK_DOT3 : TK_DOT2;
    case '=':
        if (lx_match(l, '>')) return TK_ASSOC;
        if (lx_match(l, '~')) return TK_MATCH;
        if (!lx_match(l, '=')) return TK_ASSIGN;
        return lx_match(l, '=') ? TK_EQ3 : TK_EQ;
    case '!':
        if (lx_match(l, '=')) return TK_NE;
        return lx_match(l, '~') ? TK_NMATCH : TK_BANG;
    case '<':
        if (lx_match(l, '<')) return assignable(l, TK_SHL);
        if (!lx_match(l, '=')) return TK_LT;
        return lx_match(l, '>') ? TK_CMP : TK_LE;
    case '>':
        if (lx_match(l, '>')) return assignable(l, TK_SHR);
        return lx_match(l, '=') ? TK_GE : TK_GT;
    case '&':
        if (lx_match(l, '.')) return TK_SAFE_NAV;
        return assignable(l, lx_match(l, '&') ? TK_AND_AND : TK_AMP);
    case '|': return assignable(l, lx_match(l, '|') ? TK_OR_OR : TK_PIPE);
    case '*': return assignable(l, lx_match(l, '*') ? TK_POW : TK_STAR);
    case '-':
        if (lx_match(l, '>')) return TK_ARROW;
        return assignable(l, TK_MINUS);
    case '+': return assignable(l, TK_PLUS);
    case '/': return assignable(l, TK_SLASH);
    case '%': return assignable(l, TK_PERCENT);
    case '^': return assignable(l, TK_CARET);
    default:
        *error = "unexpected character";
        return TK_ERROR;
    }
}
