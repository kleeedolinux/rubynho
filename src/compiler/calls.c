#include "parser.h"

typedef struct {
    uint16_t count;
    bool explicit_args;
    bool pass_block;
    bool packed;
    bool keywords;
} Arguments;

/* In command position "f -1" is a call, but "f - 1" is subtraction.
 * Brackets without whitespace start an index, braces start a block. */
static bool starts_arguments(Parser *p) {
    switch (p->cur.kind) {
    case TK_IDENT: case TK_CONST: case TK_IVAR: case TK_CVAR: case TK_GVAR:
    case TK_STRING: case TK_SYMBOL: case TK_WORDS: case TK_REGEX:
    case TK_INT: case TK_FLOAT: case TK_NIL: case TK_TRUE: case TK_FALSE:
    case TK_SELF: case TK_FILE: case TK_LINE: case TK_ENCODING:
    case TK_BEGIN: case TK_CASE: case TK_YIELD: case TK_SUPER:
    case TK_ARROW: case TK_BANG: case TK_TILDE: case TK_DEFINED:
    case TK_LPAREN:
        return true;
    case TK_LBRACKET: case TK_COLON2:
        return p->cur.spaced;
    case TK_AMP: case TK_PLUS: case TK_MINUS: case TK_POW: case TK_STAR:
        return p->cur.spaced && !rn_p_peek(p).spaced;
    default:
        return false;
    }
}

static void dispatch(Parser *p, Op op, uint32_t a, uint16_t b, Arguments args) {
    uint32_t i = rn_p_emit(p, op, a, b);
    if (!p->failed)
        p->scope->fn->code[i].flags = (args.packed ? 2 : 0) |
            (op == OP_SUPER && args.pass_block ? 4 : 0) |
            (args.keywords ? RN_CALL_KEYWORDS : 0);
}

static bool load_hidden(Parser *p, const char *name) {
    uint32_t slot;
    uint16_t depth;
    if (!rn_p_resolve_local(p, rn_p_spelling(name), &slot, &depth)) return false;
    rn_p_emit(p, OP_GET_LOCAL, slot, depth);
    return true;
}

/* Lower &:name to a lambda. The first yielded value becomes the receiver
 * and the rest are forwarded. A single array stays a single receiver. */
static void block_argument(Parser *p) {
    Token name = p->cur;
    if (name.kind == TK_RPAREN) {
        if (!load_hidden(p, "<block>")) rn_p_syntax(p, "no anonymous block parameter");
        return;
    }
    if (name.kind != TK_SYMBOL || name.len < 2 || name.start[0] != ':' ||
        name.start[1] == '"' || name.start[1] == '\'') {
        rn_p_expr(p, PREC_ASSIGN);
        return;
    }
    rn_p_advance(p);
    ++name.start;
    --name.len;
    Scope s;
    if (!rn_p_begin_scope(p, &s, S_LAMBDA, rn_p_spelling("<symbol>"))) return;
    s.fn->locals = s.fn->arity = 2;
    s.fn->min_arity = 1;
    s.fn->has_rest = true;
    rn_p_emit(p, OP_GET_LOCAL, 0, 0);
    rn_p_emit(p, OP_GET_LOCAL, 1, 0);
    dispatch(p, OP_SEND, rn_p_name_const(p, name), 1, (Arguments){.packed = true});
    uint32_t fn = rn_p_end_scope(p);
    rn_p_emit(p, OP_CLOSURE, fn, 0);
}

/* Only calls with a splat allocate an array. Keep it private so packed
 * setters can safely append their right-hand side to the same array. */
static void pack(Parser *p, Arguments *args) {
    if (args->packed) return;
    rn_p_emit(p, OP_ARRAY, args->count, 0);
    args->count = 1;
    args->packed = true;
}

static void argument(Parser *p, Arguments *args) {
    if (rn_p_match(p, TK_STAR)) {
        pack(p, args);
        rn_p_skip_nl(p);
        if (p->cur.kind == TK_RPAREN || p->cur.kind == TK_COMMA ||
            p->cur.kind == TK_RBRACKET) {
            if (!load_hidden(p, "<rest>")) rn_p_syntax(p, "no anonymous rest parameter");
        } else {
            rn_p_emit(p, OP_SELF, 0, 0);
            rn_p_expr(p, PREC_ASSIGN);
            rn_p_send_name(p, "Array", 1);
        }
        rn_p_send_name(p, "concat", 1);
        return;
    }
    if (rn_p_starts_label(p)) {
        args->keywords = true;
        rn_p_keyword_hash(p);
    } else {
        rn_p_expr(p, PREC_ASSIGN);
        if (p->cur.kind == TK_ASSOC) {
            args->keywords = true;
            rn_p_keyword_hash(p);
        }
    }
    if (args->packed) rn_p_send_name(p, "<<", 1);
    else ++args->count;
}

/* An unparenthesized command's arguments may capture brace blocks, but
 * "do ... end" binds to the outer call. Restore that context after ')'. */
static Arguments arguments(Parser *p, TokenKind close) {
    Arguments args = {0};
    if (close == TK_EOF) {
        if (p->cur.kind == TK_LPAREN && !p->cur.spaced) {
            rn_p_advance(p);
            close = TK_RPAREN;
        } else if (!starts_arguments(p)) return args;
    }
    args.explicit_args = true;
    unsigned saved = p->scope->suppress_do;
    p->scope->suppress_do = close == TK_EOF ? saved + 1 : 0;
    if (close != TK_EOF) rn_p_skip_nl(p);
    while (!p->failed && (close == TK_EOF || p->cur.kind != close)) {
        if (p->cur.kind == TK_DOT3 && close == TK_RPAREN && rn_p_peek(p).kind == close) {
            uint32_t slot;
            uint16_t depth;
            rn_p_advance(p);
            pack(p, &args);
            if (!rn_p_resolve_local(p, rn_p_spelling("<forwarding>"), &slot, &depth) ||
                !load_hidden(p, "<rest>")) {
                rn_p_syntax(p, "unexpected argument forwarding");
                break;
            }
            rn_p_send_name(p, "concat", 1);
            /* The hidden slot holds nil when the caller passed no keywords. */
            rn_p_emit(p, OP_GET_LOCAL, slot, depth);
            rn_p_send_name(p, "<<", 1);
            args.keywords = true;
            if (!load_hidden(p, "<block>")) rn_p_syntax(p, "missing forwarded block");
            args.pass_block = true;
            break;
        }
        if (rn_p_match(p, TK_AMP)) {
            args.pass_block = true;
            block_argument(p);
            break;
        }
        if (args.count == UINT16_MAX || args.count >= RN_STACK_MAX - 1) {
            rn_p_syntax(p, "too many arguments");
            break;
        }
        argument(p, &args);
        if (!rn_p_match(p, TK_COMMA)) break;
        rn_p_skip_nl(p);
    }
    if (close != TK_EOF) {
        rn_p_skip_nl(p);
        rn_p_expect(p, close);
    }
    p->scope->suppress_do = saved;
    return args;
}

static void literal_block(Parser *p, Arguments *args, ScopeKind kind) {
    Token open = p->cur;
    if (open.kind == TK_LBRACE || (open.kind == TK_DO && !p->scope->suppress_do)) {
        if (args->pass_block) {
            rn_p_syntax(p, "both block argument and literal block given");
            return;
        }
        rn_p_advance(p);
        rn_p_block(p, open, kind);
        args->pass_block = true;
    }
}

static void finish_call(Parser *p, Token name, Arguments args) {
    literal_block(p, &args, rn_p_named(name, "lambda") ? S_LAMBDA : S_BLOCK);
    dispatch(p, args.pass_block ? OP_SEND_BLOCK : OP_SEND,
             rn_p_name_const(p, name), args.count, args);
}

static bool writing(Parser *p) {
    return p->cur.kind == TK_ASSIGN || p->cur.kind == TK_OP_ASSIGN;
}

void rn_p_parse_call(Parser *p, Token name, bool is_bare) {
    if (!is_bare && writing(p)) {
        rn_p_member_write(p, name, 0, false);
        return;
    }
    Arguments args = arguments(p, TK_EOF);
    if (is_bare && !args.count && !args.pass_block &&
        (rn_p_named(name, "raise") || rn_p_named(name, "fail")) &&
        p->cur.kind != TK_LBRACE && p->cur.kind != TK_DO &&
        load_hidden(p, "<exception>")) {
        /* During normal completion an ensure clause has no pending error.
         * Calling raise without arguments differs from calling raise(nil). */
        rn_p_emit(p, OP_DUP, 0, 0);
        uint32_t no_error = rn_p_jump(p, OP_JUMP_FALSE);
        rn_p_emit(p, OP_SEND, rn_p_name_const(p, name), 1);
        uint32_t done = rn_p_jump(p, OP_JUMP);
        rn_p_patch(p, no_error);
        rn_p_emit(p, OP_POP, 0, 0);
        rn_p_emit(p, OP_SEND, rn_p_name_const(p, name), 0);
        rn_p_patch(p, done);
        return;
    }
    finish_call(p, name, args);
}

void rn_p_postfix(Parser *p, Token op) {
    if (op.kind == TK_LBRACKET) {
        Arguments args = arguments(p, TK_RBRACKET);
        Token name = rn_p_spelling("[]");
        if (writing(p) && !args.pass_block) rn_p_member_write(p, name, args.count, args.packed);
        else finish_call(p, name, args);
        return;
    }
    rn_p_skip_nl(p);
    Token name = p->cur;
    if (name.kind == TK_LPAREN) {
        name = rn_p_spelling("call");
    } else if (rn_p_method_name(name.kind)) {
        rn_p_advance(p);
        if (name.kind == TK_LBRACKET) {
            rn_p_expect(p, TK_RBRACKET);
            bool setter = !p->cur.spaced && rn_p_match(p, TK_ASSIGN);
            name = rn_p_spelling(setter ? "[]=" : "[]");
        } else if (op.kind == TK_COLON2 && name.kind == TK_CONST &&
                   p->cur.kind != TK_LPAREN) {
            rn_p_emit(p, OP_GET_SCOPED_CONST, rn_p_name_const(p, name), 0);
            return;
        }
    } else {
        rn_p_syntax(p, "expected method name after receiver");
        return;
    }
    uint32_t skip = 0;
    if (op.kind == TK_SAFE_NAV) {
        /* Keep nil as the result and skip argument evaluation. Comparing
         * with nil on the left bypasses an overridden receiver.==. */
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_emit(p, OP_NIL, 0, 0);
        rn_p_emit(p, OP_SWAP, 0, 0);
        rn_p_emit(p, OP_EQ, 0, 0);
        skip = rn_p_jump(p, OP_JUMP_TRUE);
    }
    rn_p_parse_call(p, name, false);
    if (op.kind == TK_SAFE_NAV) rn_p_patch(p, skip);
}

/* Ruby's bare super forwards the current values of parameter locals,
 * including defaults and edits to **rest. Rebuild the private keyword
 * slot only at a forwarding site. A nested block uses its lexical method. */
static void super_keywords(Parser *p) {
    Scope *scope = p->scope;
    uint16_t depth = 0;
    while (scope && (scope->kind == S_BLOCK || scope->kind == S_LAMBDA)) {
        scope = scope->parent;
        ++depth;
    }
    if (!scope || !scope->fn->keywords || p->failed) return;
    uint32_t slot = scope->fn->arity;
    uint32_t limit = scope->fn->locals;
    bool built = false;
    for (uint32_t i = slot + 1; i < limit; i++) {
        if (scope->locals[i].kind != LOCAL_KWREST) continue;
        rn_p_emit(p, OP_HASH, 0, 0);
        rn_p_emit(p, OP_GET_LOCAL, i, depth);
        rn_p_send_name(p, "merge!", 1);
        built = true;
        break;
    }
    uint32_t count = 0;
    for (uint32_t i = slot + 1; i < limit && !p->failed; i++) {
        if (scope->locals[i].kind != LOCAL_KEYWORD) continue;
        Token key = rn_p_local_name(scope->locals[i]);
        rn_p_emit(p, OP_CONST, rn_p_name_const(p, key), 0);
        rn_p_emit(p, OP_GET_LOCAL, i, depth);
        ++count;
    }
    if (count) {
        rn_p_emit(p, OP_HASH, count, 0);
        if (built) rn_p_send_name(p, "merge!", 1);
    }
    if (count || built) {
        rn_p_emit(p, OP_SET_LOCAL, slot, depth);
        rn_p_emit(p, OP_POP, 0, 0);
    }
}

void rn_p_parse_yield_super(Parser *p, Token keyword) {
    Arguments args = arguments(p, TK_EOF);
    if (keyword.kind == TK_YIELD) {
        if (args.pass_block) rn_p_syntax(p, "unexpected block argument to yield");
        dispatch(p, OP_YIELD, args.count, 0, args);
    } else {
        literal_block(p, &args, S_BLOCK);
        if (!args.explicit_args) super_keywords(p);
        dispatch(p, OP_SUPER, args.count, !args.explicit_args, args);
    }
}
