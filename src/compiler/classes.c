#include "parser.h"

/* An alias can use bare method names (including operators and setters) or
 * symbol literals. Treat the next name after a symbol as a fresh expression. */
static void method_symbol(Parser *p) {
    Token name = p->cur;
    if (name.kind == TK_SYMBOL) {
        p->lex.expr_begin = true;
        rn_p_advance(p);
        rn_p_literal(p, name);
        return;
    }
    if (!rn_p_method_name(name.kind)) {
        rn_p_syntax(p, "expected method name or symbol");
        return;
    }
    rn_p_advance(p);
    if (name.kind == TK_LBRACKET) {
        rn_p_expect(p, TK_RBRACKET);
        name = rn_p_spelling(!p->cur.spaced && rn_p_match(p, TK_ASSIGN) ? "[]=" : "[]");
    } else if ((name.kind == TK_IDENT || name.kind == TK_CONST) &&
               p->cur.start == name.start + name.len && rn_p_match(p, TK_ASSIGN)) {
        ++name.len;
    }
    rn_p_emit(p, OP_CONST, rn_p_name_const(p, name), 0);
}

static void change_methods(Parser *p, bool alias) {
    Scope *s = p->scope;
    while (s->kind == S_BLOCK || s->kind == S_LAMBDA) s = s->parent;
    do {
        rn_p_skip_nl(p);
        if (s->kind == S_TOP) {
            rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_obj(RN_CLASS, p->L->object_class)), 0);
        } else {
            rn_p_emit(p, OP_SELF, 0, 0);
            if (s->kind == S_METHOD) rn_p_send_name(p, "class", 0);
        }
        method_symbol(p);
        if (alias) method_symbol(p);
        rn_p_send_name(p, alias ? "alias_method" : "undef_method", alias ? 2 : 1);
        rn_p_emit(p, OP_POP, 0, 0);
    } while (!alias && rn_p_match(p, TK_COMMA));
    rn_p_emit(p, OP_NIL, 0, 0);
}

void rn_p_class_def(Parser *p, Token keyword) {
    if (keyword.kind == TK_ALIAS || keyword.kind == TK_UNDEF) {
        change_methods(p, keyword.kind == TK_ALIAS);
        return;
    }
    bool module = keyword.kind == TK_MODULE;
    for (Scope *s = p->scope; s && s->kind != S_CLASS; s = s->parent) {
        if (s->kind == S_METHOD) {
            rn_p_syntax(p, "class or module definition in method body");
            return;
        }
    }
    /* Resolve the namespace outside the new lexical scope. The VM consumes
     * an explicit owner from below the superclass operand. */
    bool scoped = false;
    if (rn_p_match(p, TK_COLON2)) {
        rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_obj(RN_CLASS, p->L->object_class)), 0);
        scoped = true;
    } else if (p->cur.kind == TK_SELF || p->cur.kind == TK_IVAR ||
               p->cur.kind == TK_GVAR || p->cur.kind == TK_IDENT ||
               p->cur.kind == TK_LPAREN) {
        rn_p_expr(p, PREC_CALL + 1);
        rn_p_expect(p, TK_COLON2);
        rn_p_skip_nl(p);
        scoped = true;
    }
    Token name = p->cur;
    rn_p_expect(p, TK_CONST);
    while (rn_p_match(p, TK_COLON2)) {
        rn_p_emit(p, scoped ? OP_GET_SCOPED_CONST : OP_GET_CONST, rn_p_name_const(p, name), 0);
        scoped = true;
        rn_p_skip_nl(p);
        name = p->cur;
        rn_p_expect(p, TK_CONST);
    }
    if (p->failed) return;
    bool inherits = rn_p_match(p, TK_LT);
    if (inherits) {
        if (module) {
            rn_p_syntax(p, "a module cannot have a superclass");
            return;
        }
        /* The superclass expression still belongs to the enclosing scope. */
        rn_p_skip_nl(p);
        rn_p_expr(p, PREC_ASSIGN);
        if (!rn_p_separators(p)) rn_p_syntax(p, "expected newline or ';' after superclass");
    } else {
        rn_p_emit(p, OP_NIL, 0, 0);
    }
    Scope scope;
    if (!rn_p_begin_scope(p, &scope, S_CLASS, name)) return;
    /* Class and module bodies allow rescue/ensure without an explicit begin. */
    rn_p_begin_expr(p);
    uint32_t fn = rn_p_end_scope(p);
    uint32_t at = rn_p_emit(p, OP_CLASS, fn, module);
    if (!p->failed)
        p->scope->fn->code[at].flags = (uint8_t)((scoped ? 1 : 0) | (inherits ? 2 : 0));
}
