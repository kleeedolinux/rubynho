#include "parser.h"

/* Implicit names may first be used after regular locals were assigned.
 * Keep the first nine argument slots stable until resolution sets arity. */
static void implicit_params(Parser *p) {
    p->scope->auto_params = true;
    for (unsigned i = 0; i < 9 && !p->failed; ++i)
        rn_p_declare_local(p, rn_p_spelling(""));
}

/* Method, lambda and block arguments all occupy the first local slots.
 * Explicit names, including those after ';', shadow captured variables. */
bool rn_p_bind_parameter(Parser *p, bool local, TokenKind close) {
    Scope *scope = p->scope;
    Function *fn = scope->fn;
    if (!local && fn->locals != fn->arity) {
        rn_p_syntax(p, "local assignment in a non-final argument default is unsupported");
        return false;
    }
    bool rest = !local && rn_p_match(p, TK_STAR);
    if (rest && (fn->has_rest || fn->post_count)) {
        rn_p_syntax(p, "unexpected rest parameter");
        return false;
    }
    Token arg = p->cur;
    if (rest && arg.kind != TK_IDENT) {
        arg = rn_p_spelling("<rest>");
    } else {
        if (arg.kind != TK_IDENT || !arg.len || arg.start[arg.len - 1] == '?' ||
            arg.start[arg.len - 1] == '!' ||
            (arg.len == 2 && arg.start[0] == '_' &&
             arg.start[1] >= '1' && arg.start[1] <= '9')) {
            rn_p_syntax(p, "expected parameter name");
            return false;
        }
        for (uint32_t i = 0; i < fn->locals; ++i) {
            Local other = scope->locals[i];
            if (arg.len != other.len || memcmp(arg.start, other.start, arg.len)) continue;
            if (arg.start[0] != '_') {
                rn_p_syntax(p, "duplicate argument name");
                return false;
            }
            arg = rn_p_spelling("<unused>");
            break;
        }
        rn_p_advance(p);
    }
    uint32_t slot = rn_p_declare_local(p, arg);
    if (local || p->failed) return !p->failed;
    ++fn->arity;
    if (rest) {
        fn->has_rest = true;
    } else if (rn_p_match(p, TK_ASSIGN)) {
        if (fn->has_rest || fn->post_count) {
            rn_p_syntax(p, "unexpected optional parameter");
            return false;
        }
        /* Skip the default even for an explicit nil. In |x=...| a primary
         * expression stops before the closing bar. */
        uint32_t skip = rn_p_emit(p, OP_JUMP_ARG_GIVEN, 0, (uint16_t)slot);
        rn_p_skip_nl(p);
        rn_p_expr(p, close == TK_PIPE ? PREC_CALL : PREC_ASSIGN);
        rn_p_emit(p, OP_SET_LOCAL, slot, 0);
        rn_p_emit(p, OP_POP, 0, 0);
        rn_p_patch(p, skip);
    } else {
        if (slot != fn->min_arity) ++fn->post_count;
        ++fn->min_arity;
    }
    return !p->failed;
}

static void parameters(Parser *p, TokenKind close) {
    bool local = false, keywords = false, rest_keywords = false;
    bool bare = close == TK_EOF;
    rn_p_skip_nl(p);
    if (!bare && rn_p_match(p, close)) return;
    while (!p->failed) {
        if (!bare && !local && rn_p_match(p, TK_SEMI)) {
            local = true;
            rn_p_skip_nl(p);
        }
        if (local) {
            if (!rn_p_bind_parameter(p, true, close)) return;
        } else if (!rn_p_parameter_item(p, close, &keywords, &rest_keywords)) {
            return;
        }
        if (bare) {
            if (!rn_p_match(p, TK_COMMA)) break;
            rn_p_skip_nl(p);
            continue;
        }
        rn_p_skip_nl(p);
        if (rn_p_match(p, close)) break;
        if (!local && p->cur.kind == TK_SEMI) continue;
        rn_p_expect(p, TK_COMMA);
        rn_p_skip_nl(p);
        if (!local && close == TK_PIPE &&
            (p->cur.kind == TK_PIPE || p->cur.kind == TK_SEMI)) {
            Function *fn = p->scope->fn;
            if (fn->min_arity != fn->arity) {
                rn_p_syntax(p, "unexpected trailing ',' in block parameters");
                return;
            }
            /* |x,| unpacks a yielded array as if a second name were present. */
            if (fn->arity == 1) {
                rn_p_declare_local(p, rn_p_spelling("<unused>"));
                ++fn->arity;
            }
            if (rn_p_match(p, TK_PIPE)) break;
        } else if (p->cur.kind == TK_SEMI) {
            rn_p_syntax(p, "unexpected ',' before block locals");
        }
    }
    if (!p->failed) rn_p_finish_keywords(p, keywords, rest_keywords);
}

static void finish_block(Parser *p, TokenKind open) {
    if (!p->failed) {
        if (open == TK_DO) {
            rn_p_begin_expr(p);
        } else {
            rn_p_body(p);
            rn_p_expect(p, TK_RBRACE);
        }
    }
    uint32_t fn = rn_p_end_scope(p);
    rn_p_emit(p, OP_CLOSURE, fn, 0);
}

void rn_p_block(Parser *p, Token open, ScopeKind kind) {
    Scope scope;
    if (!rn_p_begin_scope(p, &scope, kind, rn_p_spelling(kind == S_BLOCK ? "<block>" : "<lambda>"))) return;
    rn_p_skip_nl(p);
    if (rn_p_match(p, TK_PIPE)) parameters(p, TK_PIPE);
    else if (!rn_p_match(p, TK_OR_OR)) implicit_params(p);
    finish_block(p, open.kind);
}

void rn_p_lambda_expr(Parser *p) {
    Scope scope;
    if (!rn_p_begin_scope(p, &scope, S_LAMBDA, rn_p_spelling("<lambda>"))) return;
    if (rn_p_match(p, TK_LPAREN)) {
        parameters(p, TK_RPAREN);
    } else if (p->cur.kind == TK_IDENT || p->cur.kind == TK_STAR ||
               p->cur.kind == TK_POW) {
        parameters(p, TK_EOF);
    } else {
        implicit_params(p);
    }
    TokenKind open = p->cur.kind;
    if (!rn_p_match(p, TK_LBRACE) && !rn_p_match(p, TK_DO))
        rn_p_syntax(p, "expected '{' or 'do' to start lambda body");
    finish_block(p, open);
}
