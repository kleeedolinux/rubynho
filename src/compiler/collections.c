#include "parser.h"

/* Only an adjacent colon is a label. In particular the colon in a
 * conditional expression must remain available to the Pratt parser. */
bool rn_p_starts_label(Parser *p) {
    Token t = p->cur;
    if (t.kind == TK_POW) return true;
    if (t.kind != TK_IDENT && t.kind != TK_CONST && t.kind != TK_STRING)
        return false;
    Token next = rn_p_peek(p);
    return next.kind == TK_COLON && next.start == t.start + t.len;
}

static bool end_list(TokenKind kind) {
    return kind == TK_RBRACE || kind == TK_RBRACKET || kind == TK_RPAREN ||
           kind == TK_EOF;
}

static void label_pair(Parser *p) {
    Token key = p->cur;
    rn_p_advance(p);
    rn_p_expect(p, TK_COLON);
    uint32_t index;
    if (rn_p_label_constant(p, key, &index)) rn_p_emit(p, OP_CONST, index, 0);
    else {
        rn_p_literal(p, key);
        rn_p_send_name(p, "to_sym", 0);
    }
    rn_p_skip_nl(p);
    if (p->cur.kind == TK_COMMA || p->cur.kind == TK_SEMI || end_list(p->cur.kind)) {
        if (key.kind == TK_STRING) rn_p_syntax(p, "quoted label requires a value");
        else rn_p_variable(p, key, PREC_CALL);
    } else {
        rn_p_expr(p, PREC_ASSIGN);
    }
}

/* Collect contiguous elements with one instruction. Split at splats and
 * before a long literal can exhaust the operand stack. Only the freshly
 * created literal is mutated, even if the first element is a splat. */
typedef struct {
    Op op;
    uint32_t count;
    bool built;
} Builder;

static void append_run(Parser *p, Builder *b) {
    if (b->built && !b->count) return;
    rn_p_emit(p, b->op, b->count, 0);
    if (b->built) rn_p_send_name(p, b->op == OP_HASH ? "merge!" : "concat", 1);
    b->count = 0;
    b->built = true;
}

/* A nil double splat contributes no entries. Check for nil explicitly so
 * false and other invalid values still raise at the merge. */
static void hash_splat(Parser *p) {
    rn_p_skip_nl(p);
    if (p->cur.kind == TK_RPAREN || p->cur.kind == TK_COMMA ||
        p->cur.kind == TK_RBRACKET) {
        uint32_t slot;
        uint16_t depth;
        if (!rn_p_resolve_local(p, rn_p_spelling("<kwrest>"), &slot, &depth)) {
            rn_p_syntax(p, "no anonymous keyword rest parameter");
            return;
        }
        rn_p_emit(p, OP_GET_LOCAL, slot, depth);
    } else {
        rn_p_expr(p, PREC_ASSIGN);
    }
    rn_p_emit(p, OP_DUP, 0, 0);
    rn_p_emit(p, OP_NIL, 0, 0);
    rn_p_emit(p, OP_EQ, 0, 0);
    uint32_t merge = rn_p_jump(p, OP_JUMP_FALSE);
    rn_p_emit(p, OP_POP, 0, 0);
    uint32_t done = rn_p_jump(p, OP_JUMP);
    rn_p_patch(p, merge);
    rn_p_send_name(p, "merge!", 1);
    rn_p_patch(p, done);
}

static bool block_follows_comma(Parser *p) {
    Lexer copy = p->lex;
    TokenKind next;
    do {
        next = lex_next(&copy).kind;
    } while (next == TK_NL);
    return next == TK_AMP;
}

static void hash_body(Parser *p, bool braces) {
    /* A trailing implicit hash may begin with an ordinary positional
     * expression. Its key is already on the stack when we reach '=>'. */
    bool have_key = !braces && p->cur.kind == TK_ASSOC;
    Builder hash = { .op = OP_HASH };
    while (!p->failed && (!braces || p->cur.kind != TK_RBRACE)) {
        if (!have_key && rn_p_match(p, TK_POW)) {
            append_run(p, &hash);
            hash_splat(p);
        } else {
            if (!have_key && rn_p_starts_label(p)) {
                label_pair(p);
            } else {
                if (!have_key) rn_p_expr(p, PREC_ASSIGN);
                rn_p_expect(p, TK_ASSOC);
                rn_p_skip_nl(p);
                rn_p_expr(p, PREC_ASSIGN);
            }
            if (++hash.count == RN_STACK_MAX / 8) append_run(p, &hash);
        }
        have_key = false;
        if (braces) rn_p_skip_nl(p);
        if (p->cur.kind != TK_COMMA) break;
        if (!braces && block_follows_comma(p)) break;
        rn_p_advance(p);
        rn_p_skip_nl(p);
        if (end_list(p->cur.kind)) break;
    }
    append_run(p, &hash);
}

void rn_p_keyword_hash(Parser *p) {
    hash_body(p, false);
}

static void array_body(Parser *p) {
    Builder array = { .op = OP_ARRAY };
    while (!p->failed && p->cur.kind != TK_RBRACKET) {
        if (rn_p_match(p, TK_STAR)) {
            append_run(p, &array);
            rn_p_skip_nl(p);
            rn_p_emit(p, OP_SELF, 0, 0);
            rn_p_expr(p, PREC_ASSIGN);
            rn_p_send_name(p, "Array", 1);
            rn_p_send_name(p, "concat", 1);
        } else {
            if (rn_p_starts_label(p)) {
                rn_p_keyword_hash(p);
            } else {
                rn_p_expr(p, PREC_ASSIGN);
                if (p->cur.kind == TK_ASSOC) rn_p_keyword_hash(p);
            }
            if (++array.count == RN_STACK_MAX / 4) append_run(p, &array);
        }
        rn_p_skip_nl(p);
        if (!rn_p_match(p, TK_COMMA)) break;
        rn_p_skip_nl(p);
    }
    rn_p_expect(p, TK_RBRACKET);
    append_run(p, &array);
}

void rn_p_collection(Parser *p, Token open) {
    unsigned saved = p->scope->suppress_do;
    p->scope->suppress_do = 0;
    rn_p_skip_nl(p);
    if (open.kind == TK_LBRACE) {
        hash_body(p, true);
        rn_p_expect(p, TK_RBRACE);
    } else {
        array_body(p);
    }
    p->scope->suppress_do = saved;
}
