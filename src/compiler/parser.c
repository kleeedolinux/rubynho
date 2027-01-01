#include "parser.h"

static void fail(Parser *p, rn_Status status, const char *msg) {
    if (p->failed) return;
    if (p->L->status == RN_OK)
        rn_fail(p->L, status, "%s:%u:%u: %s", p->filename, (unsigned)p->cur.line,
                (unsigned)p->cur.column, msg);
    p->failed = true;
    p->cur.kind = TK_EOF;
}

void rn_p_syntax(Parser *p, const char *msg) {
    fail(p, RN_SYNTAX, msg);
}

void rn_p_advance(Parser *p) {
    if (p->failed) return;
    p->prev = p->cur;
    p->cur = lex_next(&p->lex);
    if (p->cur.kind == TK_ERROR)
        rn_p_syntax(p, p->cur.error ? p->cur.error : "invalid token");
}

Token rn_p_peek(Parser *p) {
    Lexer copy = p->lex;
    return lex_next(&copy);
}

bool rn_p_match(Parser *p, TokenKind kind) {
    if (p->failed || p->cur.kind != kind) return false;
    rn_p_advance(p);
    return true;
}

void rn_p_expect(Parser *p, TokenKind kind) {
    if (rn_p_match(p, kind) || p->failed) return;
    rn_fail(p->L, RN_SYNTAX, "%s:%u:%u: expected %s, got %s", p->filename,
            (unsigned)p->cur.line, (unsigned)p->cur.column, lex_name(kind),
            lex_name(p->cur.kind));
    rn_p_syntax(p, "unexpected token");
}

void rn_p_skip_nl(Parser *p) {
    while (rn_p_match(p, TK_NL)) {}
}

bool rn_p_separators(Parser *p) {
    bool seen = false;
    while (rn_p_match(p, TK_NL) || rn_p_match(p, TK_SEMI)) seen = true;
    return seen;
}

bool rn_p_terminator(TokenKind kind) {
    switch (kind) {
    case TK_EOF: case TK_END: case TK_RBRACE: case TK_RPAREN:
    case TK_IN: case TK_ELSE: case TK_ELSIF: case TK_WHEN: case TK_RESCUE: case TK_ENSURE:
        return true;
    default:
        return false;
    }
}

Token rn_p_spelling(const char *name) {
    return (Token){ .kind=TK_IDENT, .start=name, .len=strlen(name) };
}

bool rn_p_named(Token t, const char *name) {
    return t.len == strlen(name) && !memcmp(t.start, name, t.len);
}

bool rn_p_enter(Parser *p) {
    if (p->failed) return false;
    if (p->depth >= RN_PARSE_DEPTH) {
        fail(p, RN_LIMIT, "syntax nesting limit exceeded");
        return false;
    }
    ++p->depth;
    return true;
}

void rn_p_leave(Parser *p) {
    --p->depth;
}

void rn_p_interpolation(Parser *p, Token source) {
    if (p->failed) return;
    Lexer saved = p->lex;
    Token prev = p->prev, cur = p->cur;
    lex_init(&p->lex, source.start, source.len);
    p->lex.line = source.line;
    p->lex.column = source.column;
    rn_p_advance(p);
    rn_p_body(p);
    rn_p_expect(p, TK_EOF);
    p->lex = saved;
    p->prev = prev;
    if (!p->failed) p->cur = cur;
}

static void prefix(Parser *p, Token t, int min_prec) {
    switch (t.kind) {
    case TK_SELF: rn_p_emit(p, OP_SELF, 0, 0); break;
    case TK_TRUE: rn_p_emit(p, OP_TRUE, 0, 0); break;
    case TK_FALSE: rn_p_emit(p, OP_FALSE, 0, 0); break;
    case TK_NIL: rn_p_emit(p, OP_NIL, 0, 0); break;
    case TK_LINE: rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_int(t.line)), 0); break;
    case TK_FILE:
        rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_obj(RN_STRING, p->scope->fn->source)), 0);
        break;
    case TK_INT: case TK_FLOAT: case TK_SYMBOL: case TK_WORDS:
        rn_p_literal(p, t);
        break;
    case TK_STRING:
        rn_p_literal(p, t);
        while (rn_p_match(p, TK_STRING)) {
            rn_p_literal(p, p->prev);
            rn_p_emit(p, OP_ADD, 0, 0);
        }
        break;
    case TK_STAR:
        if (min_prec < PREC_ASSIGN) rn_p_variable(p, t, min_prec);
        else rn_p_syntax(p, "unexpected splat");
        break;
    case TK_IDENT: case TK_CONST: case TK_IVAR: case TK_GVAR: case TK_CVAR:
        if (t.kind == TK_IDENT && rn_p_named(t, "lambda") &&
            (p->cur.kind == TK_LBRACE || (p->cur.kind == TK_DO && !p->scope->suppress_do))) {
            rn_p_advance(p);
            rn_p_block(p, p->prev, S_LAMBDA);
        } else {
            rn_p_variable(p, t, min_prec);
        }
        break;
    case TK_COLON2:
        rn_p_expect(p, TK_CONST);
        rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_obj(RN_CLASS, p->L->object_class)), 0);
        rn_p_emit(p, OP_GET_SCOPED_CONST, rn_p_name_const(p, p->prev), 0);
        break;
    case TK_YIELD: case TK_SUPER: rn_p_parse_yield_super(p, t); break;
    case TK_PLUS: case TK_MINUS: case TK_NOT: case TK_BANG:
    case TK_TILDE: case TK_DOT2: case TK_DOT3:
        rn_p_unary(p, t);
        break;
    case TK_LPAREN: {
        unsigned saved = p->scope->suppress_do;
        p->scope->suppress_do = 0;
        rn_p_body(p);
        rn_p_expect(p, TK_RPAREN);
        p->scope->suppress_do = saved;
        break;
    }
    case TK_LBRACE: case TK_LBRACKET: rn_p_collection(p, t); break;
    case TK_IF: case TK_UNLESS: case TK_WHILE: case TK_UNTIL:
    case TK_CASE: case TK_FOR: case TK_RETURN: case TK_BREAK:
    case TK_NEXT: case TK_REDO:
        rn_p_control(p, t);
        break;
    case TK_RETRY:
        if (p->scope->in_rescue) rn_p_emit(p, OP_JUMP, p->scope->retry_pc, 0);
        else rn_p_syntax(p, "retry outside rescue");
        break;
    case TK_DEFINED: rn_p_defined(p); break;
    case TK_BEGIN: rn_p_begin_expr(p); break;
    case TK_DEF: rn_p_method_def(p); break;
    case TK_ALIAS: case TK_UNDEF: case TK_CLASS: case TK_MODULE:
        rn_p_class_def(p, t);
        break;
    case TK_ARROW: rn_p_lambda_expr(p); break;
    default: rn_p_syntax(p, "expected expression"); break;
    }
}

void rn_p_expr(Parser *p, int min_prec) {
    if (!rn_p_enter(p)) return;
    Token t = p->cur;
    rn_p_advance(p);
    if (!p->failed) prefix(p, t, min_prec);
    while (!p->failed) {
        if (p->cur.kind == TK_NL) {
            TokenKind next = rn_p_peek(p).kind;
            if (next == TK_DOT || next == TK_SAFE_NAV || next == TK_AND_AND ||
                next == TK_OR_OR || next == TK_AND || next == TK_OR) rn_p_advance(p);
        }
        Token op = p->cur;
        if (op.kind == TK_DOT || op.kind == TK_SAFE_NAV ||
            op.kind == TK_COLON2 || op.kind == TK_LBRACKET) {
            if (min_prec > PREC_CALL) break;
            rn_p_advance(p);
            rn_p_postfix(p, op);
        } else if (min_prec == PREC_OR_WORD &&
                   (op.kind == TK_IN || op.kind == TK_ASSOC)) {
            rn_p_advance(p);
            rn_p_match_pattern(p, op.kind == TK_ASSOC);
        } else {
            int prec = rn_p_precedence(op.kind);
            if (prec == PREC_NONE || prec < min_prec) break;
            rn_p_advance(p);
            rn_p_infix(p, op);
        }
    }
    rn_p_leave(p);
}

/* Some statement modifiers and exception handlers are only discovered
 * after their body. Shift internal edges, including pending breaks. */
void rn_p_insert_op(Parser *p, uint32_t start, Op op) {
    uint32_t end = rn_p_emit(p, op, 0, 0);
    if (p->failed) return;
    if (start > end) {
        rn_p_syntax(p, "invalid instruction insertion");
        return;
    }
    Loop *loop = p->scope->loop;
    Insn *code = p->scope->fn->code;
    Insn branch = code[end];
    for (uint32_t i = end; i > start; --i) {
        Insn ins = code[i-1];
        if (ins.op == OP_JUMP || ins.op == OP_JUMP_TRUE ||
            ins.op == OP_JUMP_FALSE || ins.op == OP_TRY ||
            ins.op == OP_JUMP_ARG_GIVEN) {
            bool redo = ins.op == OP_JUMP && ins.flags == 1 &&
                        ins.a == start && start == (loop ? loop->body : 0);
            if (!redo && ins.a >= start && ins.a != UINT32_MAX) ++ins.a;
        }
        code[i] = ins;
    }
    code[start] = branch;
    if (loop && loop->breaks >= start && loop->breaks != UINT32_MAX)
        ++loop->breaks;
}

static void guard(Parser *p, uint32_t start, TokenKind kind) {
    rn_p_insert_op(p, start, OP_JUMP);
    bool repeat = kind == TK_WHILE || kind == TK_UNTIL;
    bool positive = kind == TK_IF || kind == TK_WHILE;
    uint32_t done = repeat ? rn_p_emit(p, OP_POP, 0, 0) : rn_p_jump(p, OP_JUMP);
    rn_p_patch(p, start);
    rn_p_skip_nl(p);
    rn_p_expr(p, PREC_OR_WORD);
    rn_p_emit(p, positive ? OP_JUMP_TRUE : OP_JUMP_FALSE, start + 1, 0);
    rn_p_emit(p, OP_NIL, 0, 0);
    if (!repeat) rn_p_patch(p, done);
}

void rn_p_body(Parser *p) {
    rn_p_separators(p);
    if (rn_p_terminator(p->cur.kind)) {
        rn_p_emit(p, OP_NIL, 0, 0);
        return;
    }
    while (!p->failed) {
        uint32_t start = rn_p_pc(p);
        rn_p_expr(p, PREC_OR_WORD);
        for (unsigned n = 0; !p->failed; ++n) {
            TokenKind k = p->cur.kind;
            if (k != TK_RESCUE && k != TK_IF && k != TK_UNLESS &&
                k != TK_WHILE && k != TK_UNTIL) break;
            if (n >= RN_PARSE_DEPTH) {
                fail(p, RN_LIMIT, "too many statement modifiers");
                break;
            }
            rn_p_advance(p);
            if (k == TK_RESCUE) rn_p_rescue_modifier(p, start);
            else guard(p, start, k);
        }
        bool separated = rn_p_separators(p);
        if (rn_p_terminator(p->cur.kind)) return;
        if (!separated) {
            rn_p_syntax(p, "expected newline or ';' between statements");
            return;
        }
        rn_p_emit(p, OP_POP, 0, 0);
    }
}

Function *rn_compile(rn_State *L, const char *source, size_t len, const char *name) {
    if (len > RN_SOURCE_MAX || (!source && len)) {
        rn_fail(L, len > RN_SOURCE_MAX ? RN_LIMIT : RN_API, "invalid source length");
        return NULL;
    }
    Parser p = { .L=L, .filename=name ? name : "(eval)" };
    lex_init(&p.lex, source ? source : "", len);
    rn_p_advance(&p);
    Scope top;
    if (!rn_p_begin_scope(&p, &top, S_TOP, rn_p_spelling("<main>"))) return NULL;
    rn_p_body(&p);
    rn_p_expect(&p, TK_EOF);
    rn_p_end_scope(&p);
    return p.failed || L->status != RN_OK ? NULL : top.fn;
}
