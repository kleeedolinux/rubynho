#include "parser.h"

/* Link forward jumps through their unused target until the end of the
 * expression. Long elsif chains and comma lists need no recursion. */
void rn_p_resolve_jumps(Parser *p, uint32_t head, uint16_t break_mark) {
    Function *fn = p->scope->fn;
    size_t bound = fn->count;
    while (!p->failed && head != UINT32_MAX) {
        if (head >= bound) {
            rn_p_syntax(p, "invalid branch chain");
            return;
        }
        uint32_t next = fn->code[head].a;
        if (break_mark) {
            fn->code[head].b = break_mark;
            fn->code[head].flags = 2; /* retain the break result */
        }
        rn_p_patch(p, head);
        bound = head;
        head = next;
    }
}

static void then_separator(Parser *p) {
    bool separated = rn_p_separators(p);
    if (!rn_p_match(p, TK_THEN) && !separated)
        rn_p_syntax(p, "expected 'then' or a statement separator");
}

static void otherwise(Parser *p, uint32_t exits) {
    if (rn_p_match(p, TK_ELSE)) rn_p_body(p);
    else rn_p_emit(p, OP_NIL, 0, 0);
    rn_p_expect(p, TK_END);
    rn_p_resolve_jumps(p, exits, 0);
}

static void conditional(Parser *p, bool unless) {
    uint32_t exits = UINT32_MAX;
    do {
        rn_p_skip_nl(p);
        rn_p_expr(p, PREC_OR_WORD);
        then_separator(p);
        uint32_t miss = rn_p_jump(p, unless ? OP_JUMP_TRUE : OP_JUMP_FALSE);
        rn_p_body(p);
        exits = rn_p_emit(p, OP_JUMP, exits, 0);
        rn_p_patch(p, miss);
    } while (!unless && rn_p_match(p, TK_ELSIF));
    otherwise(p, exits);
}

static void no_match(Parser *p) {
    rn_p_emit(p, OP_SELF, 0, 0);
    rn_p_emit(p, OP_GET_CONST, rn_p_name_const(p, rn_p_spelling("NoMatchingPatternError")), 0);
    rn_p_send_name(p, "raise", 1);
}

void rn_p_match_pattern(Parser *p, bool required) {
    rn_p_skip_nl(p);
    Array *checks = rn_p_pattern(p, required);
    rn_p_require_keys(p, checks);
    rn_p_emit(p, OP_SWAP, 0, 0);
    rn_p_emit(p, OP_POP, 0, 0);
    if (required) {
        uint32_t matched = rn_p_jump(p, OP_JUMP_TRUE);
        no_match(p);
        rn_p_emit(p, OP_POP, 0, 0);
        rn_p_patch(p, matched);
        rn_p_emit(p, OP_NIL, 0, 0);
    }
}

static void pattern_clauses(Parser *p) {
    uint32_t exits = UINT32_MAX;
    Array *checks = NULL;
    while (rn_p_match(p, TK_IN)) {
        rn_p_skip_nl(p);
        checks = rn_p_pattern(p, exits == UINT32_MAX);
        uint32_t miss = rn_p_jump(p, OP_JUMP_FALSE);
        if (rn_p_match(p, TK_IF) || rn_p_match(p, TK_UNLESS)) {
            bool invert = p->prev.kind == TK_UNLESS;
            rn_p_skip_nl(p);
            rn_p_expr(p, PREC_OR_WORD);
            miss = rn_p_emit(p, invert ? OP_JUMP_TRUE : OP_JUMP_FALSE, miss, 0);
        }
        then_separator(p);
        rn_p_emit(p, OP_POP, 0, 0);
        rn_p_body(p);
        exits = rn_p_emit(p, OP_JUMP, exits, 0);
        rn_p_resolve_jumps(p, miss, 0);
    }
    rn_p_emit(p, OP_POP, 0, 0);
    if (rn_p_match(p, TK_ELSE)) rn_p_body(p);
    else {
        rn_p_require_keys(p, checks);
        no_match(p);
    }
    rn_p_expect(p, TK_END);
    rn_p_resolve_jumps(p, exits, 0);
}

static void case_expr(Parser *p) {
    uint32_t exits = UINT32_MAX;
    rn_p_separators(p);
    bool selector = p->cur.kind != TK_WHEN;
    if (selector) {
        /* An inline 'in' belongs to the selector expression. Pattern
         * clauses begin after a newline or semicolon. */
        rn_p_expr(p, PREC_OR_WORD);
        rn_p_separators(p);
        if (p->cur.kind == TK_IN) {
            pattern_clauses(p);
            return;
        }
    }
    rn_p_expect(p, TK_WHEN);
    while (!p->failed) {
        uint32_t matches = UINT32_MAX;
        while (!p->failed) {
            rn_p_skip_nl(p);
            if (selector) rn_p_emit(p, OP_DUP, 0, 0);
            rn_p_expr(p, PREC_ASSIGN);
            if (selector) {
                /* Keep the selector for later clauses. Ruby invokes
                 * pattern === selector, in this order. */
                rn_p_emit(p, OP_SWAP, 0, 0);
                rn_p_emit(p, OP_CASE_EQ, 0, 0);
            }
            if (!rn_p_match(p, TK_COMMA)) break;
            matches = rn_p_emit(p, OP_JUMP_TRUE, matches, 0);
        }
        then_separator(p);
        uint32_t miss = rn_p_jump(p, OP_JUMP_FALSE);
        rn_p_resolve_jumps(p, matches, 0);
        if (selector) rn_p_emit(p, OP_POP, 0, 0);
        rn_p_body(p);
        exits = rn_p_emit(p, OP_JUMP, exits, 0);
        rn_p_patch(p, miss);
        if (!rn_p_match(p, TK_WHEN)) break;
    }
    if (selector) rn_p_emit(p, OP_POP, 0, 0);
    otherwise(p, exits);
}

static void loop_condition(Parser *p) {
    rn_p_skip_nl(p);
    ++p->scope->suppress_do;
    rn_p_expr(p, PREC_OR_WORD);
    --p->scope->suppress_do;
    if (!rn_p_match(p, TK_DO) && !rn_p_separators(p))
        rn_p_syntax(p, "expected 'do' or a statement separator");
}

static void while_expr(Parser *p, bool until) {
    Loop loop = { .condition = rn_p_pc(p), .breaks = UINT32_MAX,
                  .parent = p->scope->loop };
    loop_condition(p);
    uint32_t exit = rn_p_jump(p, until ? OP_JUMP_TRUE : OP_JUMP_FALSE);
    loop.body = rn_p_pc(p);
    p->scope->loop = &loop;
    rn_p_body(p);
    p->scope->loop = loop.parent;
    rn_p_expect(p, TK_END);
    rn_p_emit(p, OP_POP, 0, 0);
    rn_p_emit(p, OP_JUMP, loop.condition, 0);
    rn_p_patch(p, exit);
    rn_p_emit(p, OP_NIL, 0, 0);
    rn_p_resolve_jumps(p, loop.breaks, loop.mark);
    /* A transfer from a nested expression can leave unfinished operands
     * on the stack. Save its entry depth once, before the loop header.
     * Loops with no such transfers pay no extra cost. */
    if (loop.mark && !p->failed) {
        rn_p_insert_op(p, loop.condition, OP_MARK_STACK);
        rn_p_patch_to(p, loop.condition, loop.mark - 1u);
    }
}

static void for_expr(Parser *p) {
    /* Each yielded argument goes into an anonymous block parameter, then
     * into the corresponding variable visible in the surrounding scope. */
    Scope child;
    if (!rn_p_begin_scope(p, &child, S_BLOCK, rn_p_spelling("for"))) return;
    do {
        rn_p_skip_nl(p);
        Token var = p->cur;
        rn_p_expect(p, TK_IDENT);
        uint32_t slot;
        uint16_t depth;
        if (p->failed || !rn_p_assign_local(p, var, &slot, &depth)) break;
        uint32_t param = rn_p_declare_local(p, rn_p_spelling("<item>"));
        if (p->failed) break;
        ++child.fn->arity;
        rn_p_emit(p, OP_GET_LOCAL, param, 0);
        rn_p_emit(p, OP_SET_LOCAL, slot, depth);
        rn_p_emit(p, OP_POP, 0, 0);
    } while (rn_p_match(p, TK_COMMA));
    rn_p_expect(p, TK_IN);
    p->scope = child.parent;
    loop_condition(p);
    p->scope = &child;
    rn_p_body(p);
    rn_p_expect(p, TK_END);
    uint32_t fn = rn_p_end_scope(p);
    rn_p_emit(p, OP_CLOSURE, fn, 0);
    rn_p_emit(p, OP_SEND_BLOCK, rn_p_name_const(p, rn_p_spelling("each")), 0);
}

static bool implicit_nil(TokenKind k) {
    return rn_p_terminator(k) || k == TK_NL || k == TK_SEMI ||
           k == TK_IF || k == TK_UNLESS || k == TK_WHILE || k == TK_UNTIL ||
           k == TK_AND || k == TK_OR;
}

static void transfer(Parser *p, TokenKind keyword) {
    Loop *loop = p->scope->loop;
    bool block = p->scope->kind == S_BLOCK || p->scope->kind == S_LAMBDA;
    if (keyword != TK_RETURN && !loop && !block) {
        rn_p_syntax(p, "loop control outside a loop or block");
        return;
    }
    if (loop && keyword != TK_RETURN && !loop->mark)
        loop->mark = (uint16_t)(rn_p_declare_local(p, rn_p_spelling("<loop>")) + 1u);
    if (keyword == TK_REDO) {
        uint32_t at = rn_p_emit(p, OP_JUMP, loop ? loop->body : 0, loop ? loop->mark : 0);
        if (!p->failed) p->scope->fn->code[at].flags = 1;
        return;
    }
    if (implicit_nil(p->cur.kind)) {
        rn_p_emit(p, OP_NIL, 0, 0);
    } else {
        uint32_t count = 0;
        do {
            rn_p_skip_nl(p);
            rn_p_expr(p, PREC_ASSIGN);
            ++count;
        } while (rn_p_match(p, TK_COMMA));
        if (count > 1) rn_p_emit(p, OP_ARRAY, count, 0);
    }
    if (keyword == TK_RETURN) {
        uint16_t depth = 0;
        for (Scope *s = p->scope; s && s->kind == S_BLOCK; s = s->parent)
            ++depth;
        uint32_t at = rn_p_emit(p, OP_RETURN, 0, depth);
        if (!p->failed && depth) p->scope->fn->code[at].flags = 1;
    } else if (!loop) {
        rn_p_emit(p, keyword == TK_BREAK ? OP_BREAK : OP_NEXT, 0, 0);
    } else if (keyword == TK_BREAK) {
        loop->breaks = rn_p_emit(p, OP_JUMP, loop->breaks, 0);
    } else {
        rn_p_emit(p, OP_POP, 0, 0);
        rn_p_emit(p, OP_JUMP, loop->condition, loop->mark);
    }
}

void rn_p_control(Parser *p, Token keyword) {
    switch (keyword.kind) {
    case TK_IF: case TK_UNLESS: conditional(p, keyword.kind == TK_UNLESS); break;
    case TK_WHILE: case TK_UNTIL: while_expr(p, keyword.kind == TK_UNTIL); break;
    case TK_FOR: for_expr(p); break;
    case TK_CASE: case_expr(p); break;
    default: transfer(p, keyword.kind); break;
    }
}
