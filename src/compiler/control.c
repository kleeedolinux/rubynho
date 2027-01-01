#include "parser.h"

/* Link forward jumps through their unused target until the end of the
 * expression. Long elsif chains and comma lists need no recursion. */
static void resolve_jumps(Parser *p, uint32_t head, uint16_t break_mark) {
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
    resolve_jumps(p, exits, 0);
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

typedef struct {
    uint32_t start, bindings;
} Pattern;

static void pattern(Parser *p, Pattern *ctx);

static void bind_pattern(Parser *p, Pattern *ctx, Token var) {
    uint32_t slot;
    uint16_t depth;
    if (!rn_p_assign_local(p, var, &slot, &depth)) return;
    if (var.len && var.start[0] != '_') {
        for (uint32_t i = ctx->start; i < rn_p_pc(p); ++i) {
            Insn ins = p->scope->fn->code[i];
            if (ins.op == OP_SET_LOCAL && ins.a == slot && ins.b == depth) {
                rn_p_syntax(p, "duplicate pattern variable");
                return;
            }
        }
        ++ctx->bindings;
    }
    rn_p_emit(p, OP_SET_LOCAL, slot, depth);
}

/* Each pattern leaves the candidate in place, with a boolean above it.
 * A failed child discards its candidate before jumping to the common miss. */
static void container_pattern(Parser *p, Pattern *ctx, TokenKind close) {
    /* TK_EOF here means a hash pattern written without braces. */
    bool hash = close != TK_RBRACKET;
    bool braced = close != TK_EOF;
    rn_p_emit(p, OP_DUP, 0, 0);
    rn_p_emit(p, OP_GET_CONST, rn_p_name_const(p, rn_p_spelling(hash ? "Hash" : "Array")), 0);
    rn_p_emit(p, OP_SWAP, 0, 0);
    rn_p_emit(p, OP_CASE_EQ, 0, 0);
    uint32_t failed = rn_p_jump(p, OP_JUMP_FALSE);

    rn_p_skip_nl(p);
    uint32_t size = 0, compare = 0, count = 0;
    if (!hash || (braced && p->cur.kind == close)) {
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_send_name(p, "length", 0);
        size = rn_p_emit(p, OP_CONST, 0, 0);
        compare = rn_p_emit(p, OP_EQ, 0, 0);
        failed = rn_p_emit(p, OP_JUMP_FALSE, failed, 0);
    }
    while (!p->failed && p->cur.kind != close) {
        Token key = p->cur;
        uint32_t index;
        if (hash) {
            rn_p_expect(p, TK_IDENT);
            rn_p_expect(p, TK_COLON);
            if (braced) rn_p_skip_nl(p);
            index = rn_p_name_const(p, key);
            rn_p_emit(p, OP_DUP, 0, 0);
            rn_p_emit(p, OP_CONST, index, 0);
            rn_p_send_name(p, "key?", 1);
            failed = rn_p_emit(p, OP_JUMP_FALSE, failed, 0);
        } else {
            if (rn_p_match(p, TK_STAR)) {
                if (!p->failed) p->scope->fn->code[compare].op = OP_GE;
                if (rn_p_match(p, TK_IDENT)) {
                    Token rest = p->prev;
                    rn_p_emit(p, OP_DUP, 0, 0);
                    rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_int(count)), 0);
                    rn_p_emit(p, OP_NIL, 0, 0);
                    rn_p_emit(p, OP_RANGE, 0, 0);
                    rn_p_send_name(p, "[]", 1);
                    bind_pattern(p, ctx, rest);
                    rn_p_emit(p, OP_POP, 0, 0);
                }
                rn_p_skip_nl(p);
                break;
            }
            index = rn_p_constant(p, rn_int(count));
        }
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_emit(p, OP_CONST, index, 0);
        rn_p_send_name(p, "[]", 1);
        TokenKind next = p->cur.kind;
        bool omitted = next == close || next == TK_COMMA ||
            (!braced && (next == TK_NL || next == TK_SEMI || next == TK_THEN ||
                         rn_p_terminator(next)));
        if (hash && omitted) {
            bind_pattern(p, ctx, key);
            rn_p_emit(p, OP_POP, 0, 0);
        } else {
            pattern(p, ctx);
            rn_p_emit(p, OP_SWAP, 0, 0);
            rn_p_emit(p, OP_POP, 0, 0);
            failed = rn_p_emit(p, OP_JUMP_FALSE, failed, 0);
        }
        ++count;
        if (braced) rn_p_skip_nl(p);
        if (!rn_p_match(p, TK_COMMA)) break;
        rn_p_skip_nl(p);
        if (!p->failed && !hash && p->cur.kind == close)
            p->scope->fn->code[compare].op = OP_GE;
    }
    if (braced) rn_p_expect(p, close);
    if (size) rn_p_patch_to(p, size, rn_p_constant(p, rn_int(count)));
    rn_p_emit(p, OP_TRUE, 0, 0);
    uint32_t done = rn_p_jump(p, OP_JUMP);
    resolve_jumps(p, failed, 0);
    rn_p_emit(p, OP_FALSE, 0, 0);
    rn_p_patch(p, done);
}

static void pattern_atom(Parser *p, Pattern *ctx) {
    if (rn_p_match(p, TK_LBRACKET)) container_pattern(p, ctx, TK_RBRACKET);
    else if (rn_p_match(p, TK_LBRACE)) container_pattern(p, ctx, TK_RBRACE);
    else if (p->cur.kind == TK_IDENT && rn_p_starts_label(p)) container_pattern(p, ctx, TK_EOF);
    else if (rn_p_match(p, TK_IDENT)) {
        bind_pattern(p, ctx, p->prev);
        rn_p_emit(p, OP_TRUE, 0, 0);
    } else {
        rn_p_emit(p, OP_DUP, 0, 0);
        if (rn_p_match(p, TK_CARET)) {
            Token pin = p->cur;
            uint32_t slot;
            uint16_t depth;
            if (pin.kind == TK_LPAREN) rn_p_expr(p, PREC_CALL + 1);
            else {
                rn_p_expect(p, TK_IDENT);
                if (!rn_p_resolve_local(p, pin, &slot, &depth)) rn_p_syntax(p, "unknown pinned variable");
                else rn_p_emit(p, OP_GET_LOCAL, slot, depth);
            }
        } else {
            /* In patterns | separates alternatives, even between numbers. */
            rn_p_expr(p, PREC_SHIFT);
            if (rn_p_match(p, TK_DOT2) || rn_p_match(p, TK_DOT3)) {
                bool exclusive = p->prev.kind == TK_DOT3;
                TokenKind next = p->cur.kind;
                if (rn_p_terminator(next) || next == TK_THEN || next == TK_SEMI ||
                    next == TK_NL || next == TK_RBRACKET || next == TK_COMMA ||
                    next == TK_IF || next == TK_UNLESS || next == TK_PIPE)
                    rn_p_emit(p, OP_NIL, 0, 0);
                else rn_p_expr(p, PREC_SHIFT);
                rn_p_emit(p, OP_RANGE, exclusive, 0);
            }
        }
        rn_p_emit(p, OP_SWAP, 0, 0);
        rn_p_emit(p, OP_CASE_EQ, 0, 0);
    }
}

static void pattern(Parser *p, Pattern *ctx) {
    if (!rn_p_enter(p)) return;
    uint32_t matched = UINT32_MAX;
    uint32_t bindings = ctx->bindings;
    pattern_atom(p, ctx);
    while (rn_p_match(p, TK_PIPE)) {
        rn_p_emit(p, OP_DUP, 0, 0);
        matched = rn_p_emit(p, OP_JUMP_TRUE, matched, 0);
        rn_p_emit(p, OP_POP, 0, 0);
        rn_p_skip_nl(p);
        pattern_atom(p, ctx);
        if (ctx->bindings != bindings) rn_p_syntax(p, "variable binding in alternative pattern");
    }
    resolve_jumps(p, matched, 0);
    if (rn_p_match(p, TK_ASSOC)) {
        rn_p_emit(p, OP_DUP, 0, 0);
        uint32_t miss = rn_p_jump(p, OP_JUMP_FALSE);
        rn_p_expect(p, TK_IDENT);
        rn_p_emit(p, OP_SWAP, 0, 0);
        if (!p->failed) bind_pattern(p, ctx, p->prev);
        rn_p_emit(p, OP_SWAP, 0, 0);
        rn_p_patch(p, miss);
    }
    rn_p_leave(p);
}

static void no_match(Parser *p) {
    rn_p_emit(p, OP_SELF, 0, 0);
    rn_p_emit(p, OP_GET_CONST, rn_p_name_const(p, rn_p_spelling("NoMatchingPatternError")), 0);
    rn_p_send_name(p, "raise", 1);
}

void rn_p_match_pattern(Parser *p, bool required) {
    rn_p_skip_nl(p);
    pattern(p, &(Pattern){ .start = rn_p_pc(p) });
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
    while (rn_p_match(p, TK_IN)) {
        rn_p_skip_nl(p);
        pattern(p, &(Pattern){ .start = rn_p_pc(p) });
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
        resolve_jumps(p, miss, 0);
    }
    rn_p_emit(p, OP_POP, 0, 0);
    if (rn_p_match(p, TK_ELSE)) rn_p_body(p);
    else no_match(p);
    rn_p_expect(p, TK_END);
    resolve_jumps(p, exits, 0);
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
        resolve_jumps(p, matches, 0);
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
    resolve_jumps(p, loop.breaks, loop.mark);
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
