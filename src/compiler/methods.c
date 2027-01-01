#include "parser.h"

/* Ruby allows operator names and reserved words after def. */
bool rn_p_method_name(TokenKind k) {
    if (k >= TK_IF && k <= TK_ENCODING) return true;
    switch (k) {
    case TK_IDENT: case TK_CONST: case TK_LBRACKET:
    case TK_PLUS: case TK_MINUS: case TK_STAR: case TK_SLASH:
    case TK_PERCENT: case TK_POW: case TK_SHL: case TK_SHR:
    case TK_AMP: case TK_PIPE: case TK_CARET: case TK_TILDE:
    case TK_BANG: case TK_EQ: case TK_EQ3: case TK_NE:
    case TK_LT: case TK_GT: case TK_LE: case TK_GE:
    case TK_CMP: case TK_MATCH: case TK_NMATCH:
        return true;
    default:
        return false;
    }
}

static void receiver(Parser *p, Token t) {
    uint32_t slot;
    uint16_t depth;
    switch (t.kind) {
    case TK_SELF:
        rn_p_emit(p, OP_SELF, 0, 0);
        break;
    case TK_CONST:
        rn_p_emit(p, OP_GET_CONST, rn_p_name_const(p, t), 0);
        break;
    case TK_IVAR:
        rn_p_emit(p, OP_GET_IVAR, rn_p_name_const(p, t), 0);
        break;
    case TK_GVAR:
        rn_p_emit(p, OP_GET_GLOBAL, rn_p_name_const(p, t), 0);
        break;
    case TK_IDENT:
        if (rn_p_resolve_local(p, t, &slot, &depth))
            rn_p_emit(p, OP_GET_LOCAL, slot, depth);
        else {
            rn_p_emit(p, OP_SELF, 0, 0);
            rn_p_emit(p, OP_SEND, rn_p_name_const(p, t), 0);
        }
        break;
    default:
        rn_p_syntax(p, "invalid singleton method receiver");
    }
}

static void set_param(Parser *p, uint32_t slot) {
    rn_p_emit(p, OP_SET_LOCAL, slot, 0);
    rn_p_emit(p, OP_POP, 0, 0);
}

/* Calls lower keywords into one trailing hash. Keep a private copy on the
 * operand stack, removing bound keys to detect excess or collect **rest. */
static void start_keywords(Parser *p) {
    Function *fn = p->scope->fn;
    if (fn->locals != fn->arity) {
        rn_p_syntax(p, "local assignment in a non-final argument default is unsupported");
        return;
    }
    uint32_t slot = rn_p_declare_local(p, rn_p_spelling("<keywords>"));
    fn->keywords = true;
    rn_p_emit(p, OP_HASH, 0, 0);
    rn_p_emit(p, OP_GET_LOCAL, slot, 0);
    uint32_t done = rn_p_jump(p, OP_JUMP_FALSE);
    rn_p_emit(p, OP_GET_LOCAL, slot, 0);
    rn_p_send_name(p, "merge!", 1);
    rn_p_patch(p, done);
}

static void keyword_error(Parser *p, const char *message) {
    rn_p_emit(p, OP_SELF, 0, 0);
    rn_p_emit(p, OP_GET_CONST, rn_p_name_const(p, rn_p_spelling("ArgumentError")), 0);
    rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_str(p->L, message, strlen(message))), 0);
    rn_p_send_name(p, "raise", 2);
}

static void keyword_param(Parser *p, TokenKind close) {
    Token arg = p->cur;
    uint32_t slot = p->scope->fn->locals;
    if (!rn_p_bind_parameter(p, true, close)) return;
    p->scope->locals[slot].kind = LOCAL_KEYWORD;
    rn_p_expect(p, TK_COLON);
    if (close == TK_RPAREN) rn_p_skip_nl(p);
    uint32_t key = rn_p_name_const(p, arg);
    rn_p_emit(p, OP_DUP, 0, 0);
    rn_p_emit(p, OP_CONST, key, 0);
    rn_p_send_name(p, "key?", 1);
    uint32_t missing = rn_p_jump(p, OP_JUMP_FALSE);
    rn_p_emit(p, OP_DUP, 0, 0);
    rn_p_emit(p, OP_CONST, key, 0);
    rn_p_send_name(p, "delete", 1);
    uint32_t done = rn_p_jump(p, OP_JUMP);
    rn_p_patch(p, missing);
    if (p->cur.kind == TK_COMMA || p->cur.kind == close ||
        p->cur.kind == TK_NL || p->cur.kind == TK_SEMI ||
        (close == TK_EOF && p->scope->kind == S_LAMBDA &&
         (p->cur.kind == TK_LBRACE || p->cur.kind == TK_DO))) {
        p->scope->fn->keyword_required = true;
        keyword_error(p, "missing keyword");
    } else {
        rn_p_expr(p, close == TK_PIPE ? PREC_CALL : PREC_ASSIGN);
    }
    rn_p_patch(p, done);
    set_param(p, slot);
}

bool rn_p_parameter_item(Parser *p, TokenKind close, bool *keywords, bool *rest_keywords) {
    if (*rest_keywords) {
        rn_p_syntax(p, "unexpected argument after keyword rest parameter");
        return false;
    }
    if (!rn_p_starts_label(p)) {
        if (*keywords) rn_p_syntax(p, "positional argument after keyword parameter");
        return !p->failed && rn_p_bind_parameter(p, false, close);
    }
    if (p->cur.kind == TK_POW && rn_p_peek(p).kind == TK_NIL) {
        if (*keywords) {
            rn_p_syntax(p, "unexpected **nil after keyword parameter");
            return false;
        }
        rn_p_advance(p);
        rn_p_advance(p);
        p->scope->fn->reject_keywords = true;
        *keywords = *rest_keywords = true;
        return true;
    }
    if (!*keywords) start_keywords(p);
    if (p->failed) return false;
    *keywords = true;
    if (rn_p_match(p, TK_POW)) {
        *rest_keywords = true;
        uint32_t slot = p->scope->fn->locals;
        if (p->cur.kind == TK_IDENT) {
            if (!rn_p_bind_parameter(p, true, close)) return false;
        } else {
            rn_p_declare_local(p, rn_p_spelling("<kwrest>"));
            if (p->failed) return false;
        }
        p->scope->locals[slot].kind = LOCAL_KWREST;
        set_param(p, slot);
    } else keyword_param(p, close);
    return !p->failed;
}

void rn_p_finish_keywords(Parser *p, bool keywords, bool rest_keywords) {
    if (!keywords || rest_keywords || p->failed) return;
    rn_p_send_name(p, "empty?", 0);
    uint32_t done = rn_p_jump(p, OP_JUMP_TRUE);
    keyword_error(p, "unknown keyword");
    rn_p_emit(p, OP_POP, 0, 0);
    rn_p_patch(p, done);
}

static void methods_parameters(Parser *p, bool parens) {
    TokenKind close = parens ? TK_RPAREN : TK_EOF;
    if (parens) {
        rn_p_advance(p);
        rn_p_skip_nl(p);
        if (rn_p_match(p, TK_RPAREN)) return;
    } else if (p->cur.kind != TK_IDENT && p->cur.kind != TK_STAR &&
               p->cur.kind != TK_AMP && p->cur.kind != TK_POW) {
        return;
    }
    bool keywords = false, rest_keywords = false;
    do {
        rn_p_skip_nl(p);
        bool forward = parens && rn_p_match(p, TK_DOT3);
        if (forward) {
            Function *fn = p->scope->fn;
            if (keywords || fn->has_rest || fn->post_count || fn->locals != fn->arity) {
                rn_p_syntax(p, "unexpected forwarding parameter");
                return;
            }
            rn_p_declare_local(p, rn_p_spelling("<rest>"));
            ++fn->arity;
            fn->has_rest = true;
            fn->keywords = true;
            rn_p_declare_local(p, rn_p_spelling("<forwarding>"));
        }
        if (forward || rn_p_match(p, TK_AMP)) {
            uint32_t slot = p->scope->fn->locals;
            if (!forward && p->cur.kind == TK_IDENT) {
                if (!rn_p_bind_parameter(p, true, close)) return;
            } else rn_p_declare_local(p, rn_p_spelling("<block>"));
            rn_p_emit(p, OP_GET_BLOCK, 0, 0);
            set_param(p, slot);
            break;
        }
        if (!rn_p_parameter_item(p, close, &keywords, &rest_keywords)) return;
        if (parens) rn_p_skip_nl(p);
    } while (rn_p_match(p, TK_COMMA));
    if (parens) {
        rn_p_skip_nl(p);
        rn_p_expect(p, TK_RPAREN);
    }
    rn_p_finish_keywords(p, keywords, rest_keywords);
}

void rn_p_method_def(Parser *p) {
    Token name = p->cur;
    rn_p_advance(p);
    bool singleton = rn_p_match(p, TK_DOT) || rn_p_match(p, TK_COLON2);
    if (singleton) {
        receiver(p, name);
        rn_p_skip_nl(p);
        name = p->cur;
        rn_p_advance(p);
    }
    if (!rn_p_method_name(name.kind)) {
        rn_p_syntax(p, "expected method name");
        return;
    }
    bool setter = false;
    if (name.kind == TK_LBRACKET) {
        rn_p_expect(p, TK_RBRACKET);
        setter = !p->cur.spaced && rn_p_match(p, TK_ASSIGN);
        name = rn_p_spelling(setter ? "[]=" : "[]");
    } else if ((name.kind == TK_IDENT || name.kind == TK_CONST)
               && p->cur.start == name.start + name.len && rn_p_match(p, TK_ASSIGN)) {
        setter = true;
        ++name.len;
    }

    Scope method;
    if (!rn_p_begin_scope(p, &method, S_METHOD, name)) return;
    bool parens = p->cur.kind == TK_LPAREN;
    methods_parameters(p, parens);
    if (rn_p_match(p, TK_ASSIGN)) {
        if (setter) rn_p_syntax(p, "setter cannot use endless definition");
        if (!parens && method.fn->locals) rn_p_syntax(p, "expected argument list in parentheses");
        rn_p_skip_nl(p);
        uint32_t start = rn_p_pc(p);
        rn_p_expr(p, PREC_ASSIGN);
        if (rn_p_match(p, TK_RESCUE)) rn_p_rescue_modifier(p, start);
    } else {
        if (!parens && !rn_p_separators(p)) rn_p_syntax(p, "expected method body on new line");
        rn_p_begin_expr(p);
    }
    uint32_t fn = rn_p_end_scope(p);
    rn_p_emit(p, OP_DEF, fn, singleton);
}
