#include "parser.h"

/* Named targets store a constant index. A lexical target stores a slot
 * and the number of enclosing block environments to walk. */
typedef struct {
    Op get, set;
    uint32_t index;
    uint16_t depth;
    bool class_variable;
} Target;

static bool target(Parser *p, Token name, bool writing, Target *out) {
    *out = (Target){0};
    switch (name.kind) {
    case TK_IDENT:
        if (writing && name.len && (name.start[name.len - 1] == '!' ||
                                    name.start[name.len - 1] == '?')) {
            rn_p_syntax(p, "cannot assign to a method name");
            return false;
        }
        if (writing && name.len == 2 && name.start[0] == '_' &&
            name.start[1] >= '1' && name.start[1] <= '9') {
            rn_p_syntax(p, "cannot assign to a numbered parameter");
            return false;
        }
        out->get = OP_GET_LOCAL;
        out->set = OP_SET_LOCAL;
        bool found = writing ? rn_p_lookup_local(p, name, &out->index, &out->depth)
                             : rn_p_resolve_local(p, name, &out->index, &out->depth);
        if (!found) {
            if (!writing || p->failed) return false;
            /* A 'for' loop uses a synthetic block for iteration, but
             * introduces locals in its surrounding Ruby scope. */
            Scope *saved = p->scope;
            out->depth = 0;
            while (p->scope->kind == S_BLOCK && p->scope->parent &&
                   rn_name_is(p->scope->fn->name, "for")) {
                p->scope = p->scope->parent;
                ++out->depth;
            }
            out->index = rn_p_declare_local(p, name);
            p->scope = saved;
        }
        return !p->failed;
    case TK_CONST:
        if (writing) {
            for (Scope *s = p->scope; s && s->kind != S_CLASS; s = s->parent) {
                if (s->kind == S_METHOD) {
                    rn_p_syntax(p, "dynamic constant assignment");
                    return false;
                }
            }
        }
        out->get = OP_GET_CONST;
        out->set = OP_SET_CONST;
        break;
    case TK_CVAR: case TK_IVAR:
        out->class_variable = name.kind == TK_CVAR;
        out->get = OP_GET_IVAR;
        out->set = OP_SET_IVAR;
        break;
    case TK_GVAR:
        if (rn_p_named(name, "$!")) {
            if (writing) {
                rn_p_syntax(p, "$! is read-only");
                return false;
            }
            out->get = rn_p_resolve_local(p, rn_p_spelling("<exception>"), &out->index,
                                     &out->depth) ? OP_GET_LOCAL : OP_NIL;
            return !p->failed;
        }
        out->get = OP_GET_GLOBAL;
        out->set = OP_SET_GLOBAL;
        break;
    default:
        rn_p_syntax(p, "unsupported variable target");
        return false;
    }
    out->index = rn_p_name_const(p, name);
    return !p->failed;
}

static void store_target(Parser *p, Target t) {
    uint32_t at = rn_p_emit(p, t.set, t.index, t.depth);
    if (!p->failed && t.class_variable) p->scope->fn->code[at].flags = 1;
}

bool rn_p_assign_local(Parser *p, Token name, uint32_t *slot, uint16_t *depth) {
    Target t;
    if (name.kind != TK_IDENT || !target(p, name, true, &t)) return false;
    *slot = t.index;
    *depth = t.depth;
    return true;
}

void rn_p_assign_name(Parser *p, Token name) {
    Target t;
    if (target(p, name, true, &t)) store_target(p, t);
}

static Op compound_op(Token op) {
    static const struct { const char *text; TokenKind kind; } ops[] = {
        {"+=", TK_PLUS}, {"-=", TK_MINUS}, {"*=", TK_STAR}, {"/=", TK_SLASH},
        {"%=", TK_PERCENT}, {"**=", TK_POW}, {"<<=", TK_SHL}, {">>=", TK_SHR},
        {"|=", TK_PIPE}, {"&=", TK_AMP}, {"^=", TK_CARET}
    };
    for (size_t i = 0; i < sizeof ops / sizeof ops[0]; ++i)
        if (rn_p_named(op, ops[i].text)) return rn_p_binary_op(ops[i].kind);
    return OP_NIL;
}

/* A comma separates assignment values only in statement position.
 * In an argument list it belongs to the surrounding call. Return true
 * for a single expression whose value may need wrapping. */
static bool values(Parser *p, bool list) {
    uint32_t count = 0;
    bool packed = false;
    do {
        rn_p_skip_nl(p);
        bool splat = list && rn_p_match(p, TK_STAR);
        if (splat) {
            if (!packed) rn_p_emit(p, OP_ARRAY, count, 0);
            packed = true;
            rn_p_emit(p, OP_SELF, 0, 0);
            rn_p_skip_nl(p);
        }
        uint32_t start = rn_p_pc(p);
        rn_p_expr(p, PREC_ASSIGN);
        if (rn_p_match(p, TK_RESCUE)) rn_p_rescue_modifier(p, start);
        if (splat) {
            rn_p_send_name(p, "Array", 1);
            rn_p_send_name(p, "concat", 1);
        } else if (packed) {
            rn_p_send_name(p, "<<", 1);
        }
        ++count;
    } while (list && rn_p_match(p, TK_COMMA));
    if (!packed && count > 1) rn_p_emit(p, OP_ARRAY, count, 0);
    return !packed && count == 1;
}

static void unpack(Parser *p, const Target *items, uint32_t count) {
    if (!count) return;
    uint32_t getter = rn_p_name_const(p, rn_p_spelling("[]"));
    for (uint32_t i = 0; i < count && !p->failed; ++i) {
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_int(i)), 0);
        rn_p_emit(p, OP_SEND, getter, 1);
        store_target(p, items[i]);
        rn_p_emit(p, OP_POP, 0, 0);
    }
}

/* Work on a copy so binding *middle cannot modify the caller's array.
 * pop(n) returns as many trailing items as remain after the prefix. */
static void unpack_rest(Parser *p, const Target *items, uint32_t rest, uint32_t post) {
    rn_p_emit(p, OP_DUP, 0, 0);
    rn_p_emit(p, OP_ARRAY, 0, 0);
    rn_p_emit(p, OP_SWAP, 0, 0);
    rn_p_send_name(p, "concat", 1);
    if (rest) {
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_int(rest)), 0);
        rn_p_send_name(p, "shift", 1);
        rn_p_emit(p, OP_POP, 0, 0);
    }
    if (post) {
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_emit(p, OP_CONST, rn_p_constant(p, rn_int(post)), 0);
        rn_p_send_name(p, "pop", 1);
        rn_p_emit(p, OP_SWAP, 0, 0);
    }
    Target t = items[rest];
    if (t.set != OP_NIL) store_target(p, t);
    rn_p_emit(p, OP_POP, 0, 0);
    if (post) {
        unpack(p, items + rest + 1, post);
        rn_p_emit(p, OP_POP, 0, 0);
    }
}

/* Enter all names before compiling any of the right-hand expressions.
 * Read from the completed array so a,b = b,a sees both previous values. */
static void parallel(Parser *p, Token first) {
    Target *items = NULL;
    uint32_t count = 0, capacity = 0, rest = UINT32_MAX;
    Token name = first;
    while (!p->failed) {
        if (count == capacity) {
            if (capacity >= RN_STACK_MAX) {
                rn_p_syntax(p, "too many assignment targets");
                break;
            }
            uint32_t next = capacity ? capacity * 2 : 4;
            Target *more = rn_resize(p->L, items, capacity * sizeof(*items),
                                     next * sizeof(*items));
            if (!more) {
                rn_p_syntax(p, "cannot allocate assignment targets");
                break;
            }
            items = more;
            capacity = next;
        }
        bool anonymous = false;
        if (name.kind == TK_STAR) {
            if (rest != UINT32_MAX) {
                rn_p_syntax(p, "multiple rest targets");
                break;
            }
            rest = count;
            anonymous = p->cur.kind == TK_COMMA || p->cur.kind == TK_ASSIGN;
            if (!anonymous) {
                name = p->cur;
                rn_p_advance(p);
            }
        }
        if (anonymous) items[count] = (Target){.set=OP_NIL};
        else if (!target(p, name, true, &items[count])) break;
        ++count;
        if (!rn_p_match(p, TK_COMMA)) break;
        rn_p_skip_nl(p);
        if (p->cur.kind == TK_ASSIGN) break;
        name = p->cur;
        rn_p_advance(p);
    }
    rn_p_expect(p, TK_ASSIGN);
    if (!p->failed) {
        bool single = values(p, true);
        if (single) {
            /* Preserve the expression result even if a scalar needs wrapping. */
            rn_p_emit(p, OP_DUP, 0, 0);
            rn_p_emit(p, OP_DUP, 0, 0);
            rn_p_emit(p, OP_GET_CONST, rn_p_name_const(p, rn_p_spelling("Array")), 0);
            rn_p_emit(p, OP_SWAP, 0, 0);
            rn_p_emit(p, OP_CASE_EQ, 0, 0);
            uint32_t is_array = rn_p_jump(p, OP_JUMP_TRUE);
            rn_p_emit(p, OP_ARRAY, 1, 0);
            rn_p_patch(p, is_array);
        }
        unpack(p, items, rest < count ? rest : count);
        if (rest < count) unpack_rest(p, items, rest, count - rest - 1);
        if (single) rn_p_emit(p, OP_POP, 0, 0);
    }
    rn_resize(p->L, items, capacity * sizeof(*items), 0);
}

/* Keep the original value on a short circuit. A member write also needs
 * to discard the saved receiver and index arguments on that path. */
static uint32_t rhs(Parser *p, Token op, unsigned saved, bool list) {
    uint32_t skip = UINT32_MAX;
    Op binary = OP_NIL;
    rn_p_advance(p);
    if (op.kind == TK_OP_ASSIGN) {
        bool is_or = rn_p_named(op, "||=");
        if (is_or || rn_p_named(op, "&&=")) {
            rn_p_emit(p, OP_DUP, 0, 0);
            if (saved) {
                uint32_t write = rn_p_jump(p, is_or ? OP_JUMP_FALSE : OP_JUMP_TRUE);
                for (unsigned i = 0; i < saved && !p->failed; ++i) {
                    rn_p_emit(p, OP_SWAP, 0, 0);
                    rn_p_emit(p, OP_POP, 0, 0);
                }
                skip = rn_p_jump(p, OP_JUMP);
                rn_p_patch(p, write);
            } else {
                skip = rn_p_jump(p, is_or ? OP_JUMP_TRUE : OP_JUMP_FALSE);
            }
            rn_p_emit(p, OP_POP, 0, 0);
        } else {
            binary = compound_op(op);
            if (binary == OP_NIL) rn_p_syntax(p, "invalid assignment operator");
        }
    }
    values(p, list && op.kind == TK_ASSIGN);
    if (binary != OP_NIL) rn_p_emit(p, binary, 0, 0);
    return skip;
}

void rn_p_variable(Parser *p, Token name, int min_prec) {
    Token op = p->cur;
    if (min_prec < PREC_ASSIGN && (op.kind == TK_COMMA || name.kind == TK_STAR)) {
        parallel(p, name);
        return;
    }
    bool writing = op.kind == TK_ASSIGN || op.kind == TK_OP_ASSIGN;
    bool explicit_call = op.kind == TK_LPAREN &&
                         (name.kind == TK_IDENT || name.kind == TK_CONST);
    Target t;
    if (explicit_call || !target(p, name, writing, &t)) {
        if (!p->failed) {
            rn_p_emit(p, OP_SELF, 0, 0);
            rn_p_parse_call(p, name, true);
        }
        return;
    }
    if (op.kind != TK_ASSIGN) {
        /* ||= may introduce an uninitialized constant or class variable. */
        bool optional = (t.get == OP_GET_CONST || t.class_variable) && rn_p_named(op, "||=");
        uint32_t at = rn_p_emit(p, t.get, t.index, optional ? 1 : t.depth);
        if (!p->failed && t.class_variable) p->scope->fn->code[at].flags = 1;
    }
    if (writing) {
        uint32_t skip = rhs(p, op, 0, min_prec < PREC_ASSIGN);
        store_target(p, t);
        if (skip != UINT32_MAX) rn_p_patch(p, skip);
    }
}

static uint32_t setter_name(Parser *p, Token name) {
    if (rn_p_named(name, "[]")) return rn_p_name_const(p, rn_p_spelling("[]="));
    if (name.len > RN_SOURCE_MAX) {
        rn_p_syntax(p, "setter name too long");
        return 0;
    }
    char *text = rn_resize(p->L, NULL, 0, name.len + 1);
    if (!text) {
        rn_p_syntax(p, "cannot allocate setter name");
        return 0;
    }
    memcpy(text, name.start, name.len);
    text[name.len++] = '=';
    name.start = text;
    uint32_t index = rn_p_name_const(p, name);
    rn_resize(p->L, text, name.len, 0);
    return index;
}

static void member_send(Parser *p, uint32_t method, uint16_t argc,
                        bool packed, bool setter) {
    uint32_t at = rn_p_emit(p, OP_SEND, method, argc);
    if (!p->failed)
        p->scope->fn->code[at].flags = (setter ? 1 : 0) | (packed ? 2 : 0);
}

void rn_p_member_write(Parser *p, Token name, unsigned argc, bool packed) {
    if (argc >= UINT16_MAX || (packed && argc != 1)) {
        rn_p_syntax(p, "too many setter arguments");
        return;
    }
    Token op = p->cur;
    if (op.kind == TK_OP_ASSIGN) {
        /* Evaluate receiver and subscripts just once, even for op=. */
        rn_p_emit(p, OP_DUP_N, argc + 1, 0);
        member_send(p, rn_p_name_const(p, name), (uint16_t)argc, packed, false);
    }
    uint32_t skip = rhs(p, op, argc + 1, false);
    if (p->failed) return;
    /* Splat arguments occupy a single fresh array on the stack. */
    if (packed) rn_p_send_name(p, "<<", 1);
    else ++argc;
    member_send(p, setter_name(p, name), (uint16_t)argc, packed, true);
    if (skip != UINT32_MAX) rn_p_patch(p, skip);
}
