#include "parser.h"

/* Ruby groups | with ^, and 'and' with 'or'. An empty opcode denotes
 * a form that needs branches or a method send instead of one operation. */
static const struct {
    int prec;
    Op op;
} operators[TK_COUNT] = {
    [TK_AND]     = { PREC_OR_WORD, OP_NIL },
    [TK_OR]      = { PREC_OR_WORD, OP_NIL },
    [TK_QUESTION] = { PREC_TERNARY, OP_NIL },
    [TK_DOT2]    = { PREC_RANGE, OP_RANGE },
    [TK_DOT3]    = { PREC_RANGE, OP_RANGE },
    [TK_OR_OR]   = { PREC_OR, OP_NIL },
    [TK_AND_AND] = { PREC_AND, OP_NIL },
    [TK_EQ]      = { PREC_EQ, OP_EQ },
    [TK_EQ3]     = { PREC_EQ, OP_CASE_EQ },
    [TK_NE]      = { PREC_EQ, OP_NE },
    [TK_CMP]     = { PREC_EQ, OP_CMP },
    [TK_MATCH]   = { PREC_EQ, OP_NIL },
    [TK_NMATCH]  = { PREC_EQ, OP_NIL },
    [TK_LT]      = { PREC_CMP, OP_LT },
    [TK_LE]      = { PREC_CMP, OP_LE },
    [TK_GT]      = { PREC_CMP, OP_GT },
    [TK_GE]      = { PREC_CMP, OP_GE },
    [TK_PIPE]    = { PREC_BIT_OR, OP_OR },
    [TK_CARET]   = { PREC_BIT_OR, OP_XOR },
    [TK_AMP]     = { PREC_BIT_AND, OP_AND },
    [TK_SHL]     = { PREC_SHIFT, OP_SHL },
    [TK_SHR]     = { PREC_SHIFT, OP_SHR },
    [TK_PLUS]    = { PREC_SUM, OP_ADD },
    [TK_MINUS]   = { PREC_SUM, OP_SUB },
    [TK_STAR]    = { PREC_PRODUCT, OP_MUL },
    [TK_SLASH]   = { PREC_PRODUCT, OP_DIV },
    [TK_PERCENT] = { PREC_PRODUCT, OP_MOD },
    [TK_POW]     = { PREC_POW, OP_POW }
};

int rn_p_precedence(TokenKind kind) {
    return (unsigned)kind < TK_COUNT ? operators[kind].prec : PREC_NONE;
}

Op rn_p_binary_op(TokenKind kind) {
    return (unsigned)kind < TK_COUNT ? operators[kind].op : OP_NIL;
}

static bool range_end(TokenKind kind) {
    switch (kind) {
    case TK_EOF: case TK_SEMI: case TK_COMMA:
    case TK_RPAREN: case TK_RBRACKET: case TK_RBRACE:
    case TK_THEN: case TK_ELSE: case TK_ELSIF: case TK_END:
    case TK_WHEN: case TK_RESCUE: case TK_ENSURE: case TK_DO:
    case TK_QUESTION: case TK_COLON: case TK_ASSOC:
    case TK_AND: case TK_OR: case TK_OR_OR: case TK_AND_AND:
        return true;
    default:
        return false;
    }
}

static void range(Parser *p, TokenKind kind, bool beginless) {
    if (beginless) rn_p_emit(p, OP_NIL, 0, 0);
    if (!beginless && range_end(p->cur.kind))
        rn_p_emit(p, OP_NIL, 0, 0);
    else
        rn_p_expr(p, PREC_RANGE + 1);
    if (rn_p_precedence(p->cur.kind) == PREC_RANGE)
        rn_p_syntax(p, "chained range operators require parentheses");
    rn_p_emit(p, OP_RANGE, kind == TK_DOT3, 0);
}

void rn_p_unary(Parser *p, Token op) {
    rn_p_skip_nl(p);
    if (op.kind == TK_DOT2 || op.kind == TK_DOT3) {
        range(p, op.kind, true);
        return;
    }
    /* In -1.abs the sign belongs to the receiver. The exception is
     * exponentiation, where -2**2 means -(2**2). */
    if ((op.kind == TK_MINUS || op.kind == TK_PLUS) &&
        (p->cur.kind == TK_INT || p->cur.kind == TK_FLOAT) &&
        op.start + op.len == p->cur.start && rn_p_peek(p).kind != TK_POW) {
        rn_p_advance(p);
        if (!p->failed) rn_p_literal(p, p->prev);
        if (op.kind == TK_MINUS) rn_p_emit(p, OP_NEG, 0, 0);
        return;
    }
    /* -x**2 is -(x**2). 'not' binds more loosely than && and ||,
     * except in the parenthesized call form not(x). */
    int prec = PREC_UNARY;
    if (op.kind == TK_MINUS) prec = PREC_NEG;
    if (op.kind == TK_NOT)
        prec = p->cur.kind == TK_LPAREN && !p->cur.spaced
            ? PREC_CALL + 1 : PREC_NOT;
    rn_p_expr(p, prec);
    switch (op.kind) {
    case TK_MINUS: rn_p_emit(p, OP_NEG, 0, 0); break;
    case TK_PLUS:  rn_p_send_name(p, "+@", 0); break;
    case TK_TILDE: rn_p_emit(p, OP_BNOT, 0, 0); break;
    default:       rn_p_emit(p, OP_NOT, 0, 0); break;
    }
}

void rn_p_infix(Parser *p, Token op) {
    int prec = rn_p_precedence(op.kind);
    rn_p_skip_nl(p);
    switch (op.kind) {
    case TK_QUESTION: {
        uint32_t otherwise = rn_p_jump(p, OP_JUMP_FALSE);
        rn_p_expr(p, PREC_ASSIGN);
        rn_p_skip_nl(p);
        rn_p_expect(p, TK_COLON);
        rn_p_skip_nl(p);
        uint32_t done = rn_p_jump(p, OP_JUMP);
        rn_p_patch(p, otherwise);
        rn_p_expr(p, PREC_ASSIGN);
        rn_p_patch(p, done);
        break;
    }
    case TK_OR: case TK_AND: case TK_OR_OR: case TK_AND_AND: {
        /* Conditional jumps pop. Retain the original operand on the
         * short-circuit path, and replace it by the RHS on fallthrough. */
        bool is_or = op.kind == TK_OR || op.kind == TK_OR_OR;
        rn_p_emit(p, OP_DUP, 0, 0);
        uint32_t done = rn_p_jump(p, is_or ? OP_JUMP_TRUE : OP_JUMP_FALSE);
        rn_p_emit(p, OP_POP, 0, 0);
        rn_p_expr(p, prec + 1);
        rn_p_patch(p, done);
        break;
    }
    case TK_DOT2: case TK_DOT3:
        range(p, op.kind, false);
        break;
    default:
        rn_p_expr(p, prec + (op.kind != TK_POW));
        if (prec == PREC_EQ && rn_p_precedence(p->cur.kind) == PREC_EQ)
            rn_p_syntax(p, "chained equality operators require parentheses");
        if (op.kind == TK_MATCH || op.kind == TK_NMATCH)
            rn_p_emit(p, OP_SEND, rn_p_name_const(p, op), 1);
        else
            rn_p_emit(p, rn_p_binary_op(op.kind), 0, 0);
        break;
    }
}
