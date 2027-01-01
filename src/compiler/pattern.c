#include "parser.h"

/* A pattern leaves its original candidate and a boolean. Containers keep
 * the deconstructed view above the candidate until all children match.
 * Both remain ordinary stack roots across Ruby callbacks and collections. */
typedef struct {
    Hash *names;
    Array *checks;
    unsigned containers;
    bool strict;
    uint32_t bindings;
} Pattern;

static void pattern(Parser *p, Pattern *ctx);

static void bind_pattern(Parser *p, Pattern *ctx, Token var) {
    uint32_t slot;
    uint16_t depth;
    if (p->failed || !rn_p_assign_local(p, var, &slot, &depth)) return;
    if (var.len && var.start[0] != '_') {
        if (!ctx->names) ctx->names = rn_hash(p->L);
        if (!ctx->names) {
            rn_p_syntax(p, "cannot track pattern bindings");
            return;
        }
        size_t before = ctx->names->len;
        Value id = rn_int(((int64_t)depth << 32) | slot);
        if (!rn_hash_set(p->L, ctx->names, id, rn_bool(true)))
            rn_p_syntax(p, "cannot record pattern binding");
        else if (before == ctx->names->len)
            rn_p_syntax(p, "duplicate pattern variable");
        ++ctx->bindings;
    }
    rn_p_emit(p, OP_SET_LOCAL, slot, depth);
}

static void pattern_child(Parser *p, Pattern *ctx, uint32_t *failed) {
    rn_p_send_name(p, "[]", 1);
    pattern(p, ctx);
    rn_p_emit(p, OP_SWAP, 0, 0);
    rn_p_emit(p, OP_POP, 0, 0);
    *failed = rn_p_emit(p, OP_JUMP_FALSE, *failed, 0);
}

/* A comma outside delimiters starts an implicit array pattern. A second
 * outer star after a comma identifies a find pattern. Both decisions need
 * lookahead, but commas in nested containers and pin expressions belong
 * to those children. Leave the actual token cursor untouched. */
static bool pattern_ahead(Parser *p, bool find, bool implicit) {
    if (find && p->cur.kind != TK_STAR) return false;
    if (!find && p->cur.kind == TK_STAR) return true;
    Lexer scan = p->lex;
    unsigned depth = 0;
    bool after_comma = false;
    TokenKind kind = p->cur.kind;
    for (;;) {
        if (kind == TK_ERROR || kind == TK_EOF || kind == TK_SEMI) return false;
        if (!depth) {
            if (kind == TK_THEN || kind == TK_IF || kind == TK_UNLESS ||
                (implicit && kind == TK_NL && !after_comma) ||
                rn_p_terminator(kind)) return false;
            if (find && kind == TK_STAR && after_comma) return true;
            if (!find && kind == TK_COMMA) return true;
        }
        if (kind == TK_RBRACKET || kind == TK_RPAREN || kind == TK_RBRACE) {
            if (!depth) return false;
            --depth;
        } else if (kind == TK_LBRACKET || kind == TK_LPAREN || kind == TK_LBRACE) {
            if (++depth > RN_PARSE_DEPTH) return false;
        }
        if (kind != TK_NL) after_comma = kind == TK_COMMA;
        kind = lex_next(&scan).kind;
    }
}

/* Search consecutive windows from left to right. Failed children share a
 * retry target. Build prefix and suffix copies only for the winning window.
 * Normal instruction and interruption checks apply to each lap. */
static void find_pattern(Parser *p, Pattern *ctx, TokenKind close, uint32_t *failed) {
    rn_p_expect(p, TK_STAR);
    Token prefix = {0}, suffix = {0};
    if (rn_p_match(p, TK_IDENT)) prefix = p->prev;
    rn_p_expect(p, TK_COMMA);
    rn_p_skip_nl(p);
    uint32_t pos = rn_p_declare_local(p, rn_p_spelling("<find-pos>"));
    uint32_t last = rn_p_declare_local(p, rn_p_spelling("<find-end>"));
    uint32_t zero = rn_p_constant(p, rn_int(0));
    rn_p_emit(p, OP_DUP, 0, 0);
    rn_p_send_name(p, "length", 0);
    uint32_t width = rn_p_emit(p, OP_CONST, 0, 0);
    rn_p_emit(p, OP_SUB, 0, 0);
    rn_p_emit(p, OP_SET_LOCAL, last, 0);
    rn_p_emit(p, OP_POP, 0, 0);
    rn_p_emit(p, OP_CONST, zero, 0);
    rn_p_emit(p, OP_SET_LOCAL, pos, 0);
    rn_p_emit(p, OP_POP, 0, 0);
    uint32_t header = rn_p_pc(p);
    rn_p_emit(p, OP_GET_LOCAL, pos, 0);
    rn_p_emit(p, OP_GET_LOCAL, last, 0);
    rn_p_emit(p, OP_LE, 0, 0);
    *failed = rn_p_emit(p, OP_JUMP_FALSE, *failed, 0);
    uint32_t retry = UINT32_MAX, count = 0;
    while (!p->failed && p->cur.kind != TK_STAR) {
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_emit(p, OP_GET_LOCAL, pos, 0);
        if (count) {
            rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_int(count)), 0);
            rn_p_emit(p, OP_ADD, 0, 0);
        }
        pattern_child(p, ctx, &retry);
        ++count;
        rn_p_skip_nl(p);
        rn_p_expect(p, TK_COMMA);
        rn_p_skip_nl(p);
    }
    if (!count) rn_p_syntax(p, "find pattern requires an inner pattern");
    rn_p_expect(p, TK_STAR);
    if (rn_p_match(p, TK_IDENT)) suffix = p->prev;
    if (close != TK_EOF) {
        rn_p_skip_nl(p);
        rn_p_expect(p, close);
    }
    if (p->failed) return;
    uint32_t elements = rn_p_constant(p, rn_int(count));
    rn_p_patch_to(p, width, elements);
    if (prefix.len) {
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_emit(p, OP_CONST, zero, 0);
        rn_p_emit(p, OP_GET_LOCAL, pos, 0);
        rn_p_send_name(p, "[]", 2);
        bind_pattern(p, ctx, prefix);
        rn_p_emit(p, OP_POP, 0, 0);
    }
    if (suffix.len) {
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_emit(p, OP_GET_LOCAL, pos, 0);
        rn_p_emit(p, OP_CONST, elements, 0);
        rn_p_emit(p, OP_ADD, 0, 0);
        rn_p_emit(p, OP_NIL, 0, 0);
        rn_p_emit(p, OP_RANGE, 0, 0);
        rn_p_send_name(p, "[]", 1);
        bind_pattern(p, ctx, suffix);
        rn_p_emit(p, OP_POP, 0, 0);
    }
    uint32_t done = rn_p_jump(p, OP_JUMP);
    rn_p_resolve_jumps(p, retry, 0);
    rn_p_emit(p, OP_GET_LOCAL, pos, 0);
    rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_int(1)), 0);
    rn_p_emit(p, OP_ADD, 0, 0);
    rn_p_emit(p, OP_SET_LOCAL, pos, 0);
    rn_p_emit(p, OP_POP, 0, 0);
    rn_p_emit(p, OP_JUMP, header, 0);
    rn_p_patch(p, done);
}

/* Parse a middle splat in one pass. Until the suffix length is known,
 * link the suffix loads through their unpatched constant operands. */
static void array_pattern(Parser *p, Pattern *ctx, TokenKind close, uint32_t *failed) {
    rn_p_emit(p, OP_DUP, 0, 0);
    rn_p_send_name(p, "length", 0);
    uint32_t size = rn_p_emit(p, OP_CONST, 0, 0);
    uint32_t compare = rn_p_emit(p, OP_EQ, 0, 0);
    *failed = rn_p_emit(p, OP_JUMP_FALSE, *failed, 0);
    bool splat = false, open = false;
    uint32_t count = 0, suffix = 0, tail = UINT32_MAX, end = UINT32_MAX;
    while (!p->failed && p->cur.kind != close) {
        if (rn_p_match(p, TK_STAR)) {
            if (splat) {
                rn_p_syntax(p, "multiple array rest patterns");
                return;
            }
            splat = open = true;
            if (rn_p_match(p, TK_IDENT)) {
                Token rest = p->prev;
                rn_p_emit(p, OP_DUP, 0, 0);
                rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_int(count)), 0);
                end = rn_p_emit(p, OP_NIL, 0, 0);
                rn_p_emit(p, OP_RANGE, 0, 0);
                rn_p_send_name(p, "[]", 1);
                bind_pattern(p, ctx, rest);
                rn_p_emit(p, OP_POP, 0, 0);
            }
        } else {
            rn_p_emit(p, OP_DUP, 0, 0);
            if (splat) {
                tail = rn_p_emit(p, OP_CONST, tail, 0);
                ++suffix;
            } else rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_int(count)), 0);
            pattern_child(p, ctx, failed);
            ++count;
        }
        if (close != TK_EOF) rn_p_skip_nl(p);
        if (!rn_p_match(p, TK_COMMA)) break;
        rn_p_skip_nl(p);
        if (p->cur.kind == close || (close == TK_EOF &&
            (p->cur.kind == TK_SEMI || p->cur.kind == TK_THEN || rn_p_terminator(p->cur.kind)))) {
            open = true;
            break;
        }
    }
    if (close != TK_EOF) rn_p_expect(p, close);
    if (p->failed) return;
    Function *fn = p->scope->fn;
    if (open) fn->code[compare].op = OP_GE;
    rn_p_patch_to(p, size, rn_p_constant(p, rn_int(count)));
    if (suffix && end != UINT32_MAX && !p->failed) {
        fn->code[end].op = OP_CONST;
        rn_p_patch_to(p, end, rn_p_constant(p, rn_int(-(int64_t)suffix)));
        fn->code[end + 1].a = 1; /* prefix...-suffix */
    }
    for (int64_t i = 1; !p->failed && tail != UINT32_MAX; ++i) {
        uint32_t prev = fn->code[tail].a;
        rn_p_patch_to(p, tail, rn_p_constant(p, rn_int(-i)));
        tail = prev;
    }
}

static bool hash_pattern_end(TokenKind kind) {
    return kind == TK_THEN || kind == TK_SEMI || kind == TK_NL ||
           kind == TK_IF || kind == TK_UNLESS || rn_p_terminator(kind);
}

static void hash_pattern(Parser *p, Pattern *ctx, TokenKind close,
                         uint32_t *failed, uint32_t call) {
    Hash *keys = rn_hash(p->L);
    if (!keys) {
        rn_p_syntax(p, "cannot allocate pattern keys");
        return;
    }
    bool braced = close != TK_EOF;
    bool exact = braced && p->cur.kind == close;
    bool rest = false;
    while (!p->failed && p->cur.kind != close) {
        if (rn_p_match(p, TK_POW)) {
            if (rn_p_match(p, TK_NIL)) exact = true;
            else if (rn_p_match(p, TK_IDENT)) {
                rest = true;
                rn_p_emit(p, OP_DUP, 0, 0);
                for (size_t i = 0; i < keys->len; ++i)
                    rn_p_emit(p, OP_CONST, (uint32_t)keys->entries[i].value.as.i, 0);
                rn_p_send_name(p, "except", (uint16_t)keys->len);
                bind_pattern(p, ctx, p->prev);
                rn_p_emit(p, OP_POP, 0, 0);
            }
            if (braced) rn_p_skip_nl(p);
            break;
        }
        Token key = p->cur;
        if (!rn_p_starts_label(p) || (key.kind == TK_STRING &&
                (key.len < 2 || (*key.start != '\'' && *key.start != '"')))) {
            rn_p_syntax(p, "expected label in hash pattern");
            return;
        }
        rn_p_advance(p);
        rn_p_expect(p, TK_COLON);
        if (braced) rn_p_skip_nl(p);
        uint32_t index;
        if (p->failed) return;
        if (!rn_p_label_constant(p, key, &index)) {
            rn_p_syntax(p, "interpolation in hash pattern label");
            return;
        }
        if (p->failed) return;
        size_t count = keys->len;
        if (count >= UINT16_MAX ||
            !rn_hash_set(p->L, keys, p->scope->fn->constants[index], rn_int(index))) {
            rn_p_syntax(p, "too many hash pattern keys");
            return;
        }
        if (count == keys->len) {
            rn_p_syntax(p, "duplicate hash pattern key");
            return;
        }
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_emit(p, OP_CONST, index, 0);
        rn_p_send_name(p, "key?", 1);
        *failed = rn_p_emit(p, OP_JUMP_FALSE, *failed, 0);
        if (ctx->strict && !p->failed) {
            if (!ctx->checks) ctx->checks = rn_array(p->L, 2);
            int64_t site = ((int64_t)*failed << 16) | (2 * ctx->containers);
            if (!ctx->checks || !rn_array_push(p->L, ctx->checks, rn_int(site)))
                rn_p_syntax(p, "cannot record pattern key");
        }
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_emit(p, OP_CONST, index, 0);
        TokenKind next = p->cur.kind;
        if (next == close || next == TK_COMMA || (!braced && hash_pattern_end(next))) {
            /* Ruby checks the source spelling, not the unescaped symbol,
             * before it accepts a quoted label as a local variable. */
            if (key.kind == TK_STRING) {
                ++key.start;
                key.len -= 2;
            }
            if (!lex_local_name(key.start, key.len)) {
                rn_p_syntax(p, "expected variable name");
                return;
            }
            key.kind = TK_IDENT;
            rn_p_send_name(p, "[]", 1);
            bind_pattern(p, ctx, key);
            rn_p_emit(p, OP_POP, 0, 0);
        } else pattern_child(p, ctx, failed);
        if (braced) rn_p_skip_nl(p);
        if (!rn_p_match(p, TK_COMMA)) break;
        rn_p_skip_nl(p);
    }
    if (braced) rn_p_expect(p, close);
    if (p->failed) return;
    Function *fn = p->scope->fn;
    fn->code[call].flags = RN_PATTERN_HASH;
    if (exact) {
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_send_name(p, "length", 0);
        rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_int((int64_t)keys->len)), 0);
        rn_p_emit(p, OP_EQ, 0, 0);
        *failed = rn_p_emit(p, OP_JUMP_FALSE, *failed, 0);
    } else if (!rest) {
        /* Adjacent pool entries encode the ordered hint for deconstruct_keys.
         * Copy the existing symbols, never pointers into the growable pool. */
        Value name = fn->constants[fn->code[call].a];
        fn->code[call].flags = RN_PATTERN_KEYS;
        fn->code[call].b = (uint16_t)keys->len;
        rn_p_patch_to(p, call, rn_p_constant(p, name));
        for (size_t i = 0; !p->failed && i < keys->len; ++i)
            rn_p_constant(p, keys->entries[i].key);
    }
}

static void container_pattern(Parser *p, Pattern *ctx, TokenKind close, bool hash) {
    if (p->failed) return;
    Token name = rn_p_spelling(hash ? "deconstruct_keys" : "deconstruct");
    uint32_t protocol = rn_p_name_const(p, name);
    rn_p_emit(p, OP_DUP, 0, 0);
    rn_p_emit(p, OP_CONST, protocol, 0);
    rn_p_send_name(p, "respond_to?", 1);
    uint32_t missing = rn_p_jump(p, OP_JUMP_FALSE);
    rn_p_emit(p, OP_DUP, 0, 0);
    uint32_t call = rn_p_emit(p, OP_DECONSTRUCT, protocol, 0);
    uint32_t failed = UINT32_MAX;
    rn_p_skip_nl(p);
    ++ctx->containers;
    if (hash) hash_pattern(p, ctx, close, &failed, call);
    else if (pattern_ahead(p, true, close == TK_EOF)) {
        bool strict = ctx->strict;
        ctx->strict = false; /* A missing key can still match a later window. */
        find_pattern(p, ctx, close, &failed);
        ctx->strict = strict;
    } else array_pattern(p, ctx, close, &failed);
    --ctx->containers;
    rn_p_emit(p, OP_POP, 0, 0);
    rn_p_emit(p, OP_TRUE, 0, 0);
    uint32_t done = rn_p_jump(p, OP_JUMP);
    rn_p_resolve_jumps(p, failed, 0);
    rn_p_emit(p, OP_POP, 0, 0);
    rn_p_patch(p, missing);
    rn_p_emit(p, OP_FALSE, 0, 0);
    rn_p_patch(p, done);
}

static void pattern_atom(Parser *p, Pattern *ctx) {
    if (rn_p_match(p, TK_LBRACKET)) container_pattern(p, ctx, TK_RBRACKET, false);
    else if (rn_p_match(p, TK_LBRACE)) container_pattern(p, ctx, TK_RBRACE, true);
    else if (rn_p_starts_label(p)) container_pattern(p, ctx, TK_EOF, true);
    else if (rn_p_match(p, TK_LPAREN)) {
        rn_p_skip_nl(p);
        pattern(p, ctx);
        rn_p_skip_nl(p);
        rn_p_expect(p, TK_RPAREN);
    } else if (rn_p_match(p, TK_IDENT)) {
        bind_pattern(p, ctx, p->prev);
        rn_p_emit(p, OP_TRUE, 0, 0);
    } else {
        rn_p_emit(p, OP_DUP, 0, 0);
        if (rn_p_match(p, TK_CARET)) {
            Token pin = p->cur;
            uint32_t slot;
            uint16_t depth;
            if (pin.kind == TK_LPAREN || pin.kind == TK_IVAR ||
                pin.kind == TK_GVAR || pin.kind == TK_CVAR)
                rn_p_expr(p, PREC_CALL + 1);
            else {
                rn_p_expect(p, TK_IDENT);
                if (!rn_p_resolve_local(p, pin, &slot, &depth)) rn_p_syntax(p, "unknown pinned variable");
                else rn_p_emit(p, OP_GET_LOCAL, slot, depth);
            }
        } else {
            if (p->cur.kind == TK_CONST || p->cur.kind == TK_COLON2) {
                bool scoped = rn_p_match(p, TK_COLON2);
                if (scoped)
                    rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_obj(RN_CLASS, p->L->object_class)), 0);
                do {
                    rn_p_expect(p, TK_CONST);
                    rn_p_emit(p, scoped ? OP_GET_SCOPED_CONST : OP_GET_CONST,
                              rn_p_name_const(p, p->prev), 0);
                    scoped = true;
                } while (rn_p_match(p, TK_COLON2));
                if (rn_p_match(p, TK_LBRACKET) || rn_p_match(p, TK_LPAREN)) {
                    TokenKind close = p->prev.kind == TK_LPAREN ? TK_RPAREN : TK_RBRACKET;
                    rn_p_skip_nl(p);
                    rn_p_emit(p, OP_SWAP, 0, 0);
                    rn_p_emit(p, OP_CASE_EQ, 0, 0);
                    rn_p_emit(p, OP_DUP, 0, 0);
                    uint32_t miss = rn_p_jump(p, OP_JUMP_FALSE);
                    rn_p_emit(p, OP_POP, 0, 0);
                    container_pattern(p, ctx, close, rn_p_starts_label(p));
                    rn_p_patch(p, miss);
                    return;
                }
            } else rn_p_expr(p, PREC_SHIFT);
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
    size_t checks = ctx->checks ? ctx->checks->len : 0;
    pattern_atom(p, ctx);
    while (rn_p_match(p, TK_PIPE)) {
        /* All but the last alternative can fall through to another match. */
        if (ctx->checks) ctx->checks->len = checks;
        rn_p_emit(p, OP_DUP, 0, 0);
        matched = rn_p_emit(p, OP_JUMP_TRUE, matched, 0);
        rn_p_emit(p, OP_POP, 0, 0);
        rn_p_skip_nl(p);
        pattern_atom(p, ctx);
        if (ctx->bindings != bindings) rn_p_syntax(p, "variable binding in alternative pattern");
    }
    rn_p_resolve_jumps(p, matched, 0);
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

Array *rn_p_pattern(Parser *p, bool strict) {
    Pattern ctx = {.strict = strict};
    if (!p->failed && !rn_p_starts_label(p) && pattern_ahead(p, false, true))
        container_pattern(p, &ctx, TK_EOF, false);
    else pattern(p, &ctx);
    return ctx.checks;
}

/* Only a rightward assignment or a single clause without else commits to
 * a key error. Resolve these sites after the regular miss chain is patched. */
void rn_p_require_keys(Parser *p, const Array *checks) {
    if (!checks || p->failed) return;
    Function *fn = p->scope->fn;
    for (size_t i = 0; i < checks->len; ++i) {
        uint64_t site = (uint64_t)checks->items[i].as.i;
        size_t pc = (size_t)(site >> 16);
        if (pc < 2 || pc >= fn->count || fn->code[pc].op != OP_JUMP_FALSE ||
            fn->code[pc-2].op != OP_CONST) {
            rn_p_syntax(p, "invalid key match site");
            return;
        }
        fn->code[pc].op = OP_PATTERN_KEY;
        fn->code[pc].a = fn->code[pc-2].a;
        fn->code[pc].b = (uint16_t)site;
    }
}
