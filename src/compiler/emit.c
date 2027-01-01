#include "parser.h"

/* Internal arrays use the same accounting and failure path as the guest heap.
 * Instruction indices stay stable when code is relocated. */
static void *emit_grow(Parser *p, void *ptr, size_t *capacity, size_t width) {
    size_t next = *capacity ? *capacity * 2 : 8;
    if (*capacity > UINT32_MAX / 2 || next > SIZE_MAX / width) {
        rn_p_syntax(p, "compiler buffer too large");
        return NULL;
    }
    void *new_data = rn_resize(p->L, ptr, *capacity * width, next * width);
    if (!new_data) {
        rn_p_syntax(p, "cannot grow compiler buffer");
        return NULL;
    }
    *capacity = next;
    return new_data;
}

uint32_t rn_p_pc(Parser *p) {
    return (uint32_t)p->scope->fn->count;
}

uint32_t rn_p_emit(Parser *p, Op op, uint32_t a, uint16_t b) {
    if (p->failed || p->L->status != RN_OK) {
        rn_p_syntax(p, "compilation failed");
        return 0;
    }
    Function *fn = p->scope->fn;
    if (op == OP_CLOSURE) fn->captures = true;
    if (fn->count == fn->capacity) {
        Insn *code = emit_grow(p, fn->code, &fn->capacity, sizeof(*code));
        if (!code) return 0;
        fn->code = code;
    }
    uint32_t line = p->prev.line ? p->prev.line : p->cur.line;
    fn->code[fn->count] = (Insn){ .op=(uint8_t)op, .a=a, .b=b, .line=line };
    return (uint32_t)fn->count++;
}

uint32_t rn_p_jump(Parser *p, Op op) {
    return rn_p_emit(p, op, UINT32_MAX, 0);
}

void rn_p_patch_to(Parser *p, uint32_t at, uint32_t target) {
    if (p->failed) return;
    if (at >= rn_p_pc(p)) {
        rn_p_syntax(p, "invalid jump");
        return;
    }
    p->scope->fn->code[at].a = target;
}

void rn_p_patch(Parser *p, uint32_t at) {
    rn_p_patch_to(p, at, rn_p_pc(p));
}

uint32_t rn_p_constant(Parser *p, Value value) {
    if (p->failed || p->L->status != RN_OK) {
        rn_p_syntax(p, "cannot allocate constant");
        return 0;
    }
    Function *fn = p->scope->fn;
    if (fn->const_count == fn->const_capacity) {
        Value *pool = emit_grow(p, fn->constants, &fn->const_capacity, sizeof(*pool));
        if (!pool) return 0;
        fn->constants = pool;
    }
    fn->constants[fn->const_count] = value;
    return (uint32_t)fn->const_count++;
}

uint32_t rn_p_name_const(Parser *p, Token name) {
    if (p->failed) return 0;
    Function *fn = p->scope->fn;
    /* Repeated sends tend to be close. Bound the search on large functions. */
    for (size_t i = fn->const_count; i && fn->const_count - i < 16; --i) {
        Value v = fn->constants[i-1];
        if (v.type == RN_SYMBOL && v.as.str->len == name.len &&
            !memcmp(v.as.str->data, name.start, name.len)) return (uint32_t)(i-1);
    }
    return rn_p_constant(p, rn_symbol(p->L, name.start, name.len));
}

void rn_p_send_name(Parser *p, const char *name, uint16_t argc) {
    rn_p_emit(p, OP_SEND, rn_p_name_const(p, rn_p_spelling(name)), argc);
}

bool rn_p_begin_scope(Parser *p, Scope *child, ScopeKind kind, Token name) {
    if (p->failed) return false;
    Function *fn = rn_alloc_obj(p->L, RN_FUNCTION, sizeof(*fn));
    if (fn) {
        fn->name = rn_string(p->L, name.start, name.len);
        fn->source = p->scope ? p->scope->fn->source :
            rn_string(p->L, p->filename, strlen(p->filename));
    }
    if (!fn || !fn->name || !fn->source) {
        rn_p_syntax(p, "cannot allocate function");
        return false;
    }
    fn->block = kind == S_BLOCK;
    *child = (Scope){ .parent=p->scope, .kind=kind, .fn=fn };
    p->scope = child;
    return true;
}

uint32_t rn_p_end_scope(Parser *p) {
    Scope *s = p->scope;
    rn_p_emit(p, OP_RETURN, 0, 0);
    if (s->auto_params) s->fn->min_arity = s->fn->arity;
    if (s->auto_params && s->fn->locals == 9) s->fn->locals = s->fn->arity;
    rn_resize(p->L, s->locals, s->capacity * sizeof(*s->locals), 0);
    p->scope = s->parent;
    return p->scope ? rn_p_constant(p, rn_obj(RN_FUNCTION, s->fn)) : 0;
}

uint32_t rn_p_declare_local(Parser *p, Token name) {
    if (p->failed) return 0;
    Scope *s = p->scope;
    if (s->fn->locals >= RN_STACK_MAX) {
        rn_p_syntax(p, "too many local variables");
        return 0;
    }
    if (s->fn->locals == s->capacity) {
        Local *names = emit_grow(p, s->locals, &s->capacity, sizeof(*names));
        if (!names) return 0;
        s->locals = names;
    }
    s->locals[s->fn->locals] = rn_p_local(name);
    return s->fn->locals++;
}

static bool captures(const Scope *s) {
    return s->kind == S_BLOCK || s->kind == S_LAMBDA;
}

/* For a parameterless block, the first use determines the implicit argument
 * convention. Numbered parameters and Ruby's 'it' cannot be mixed. */
static bool implicit(Parser *p, Token name, uint32_t *slot, uint16_t *depth) {
    Scope *s = p->scope;
    if (!captures(s)) return false;
    bool it = rn_p_named(name, "it");
    if (!it && !(name.len == 2 && name.start[0] == '_' &&
                 name.start[1] >= '1' && name.start[1] <= '9')) return false;
    if (!s->auto_params || s->fn->locals < 9) {
        if (!rn_name_is(s->fn->name, "for"))
            rn_p_syntax(p, "cannot use implicit parameters with explicit arguments");
        return false;
    }
    if (!it) {
        if (s->inner_numbered) {
            rn_p_syntax(p, "numbered parameter already used in an inner block");
            return false;
        }
        for (Scope *outer = s->parent; outer && captures(outer); outer = outer->parent) {
            if (outer->auto_params && outer->fn->arity &&
                !rn_p_named(rn_p_local_name(outer->locals[0]), "it")) {
                rn_p_syntax(p, "numbered parameter already used in an outer block");
                return false;
            }
            outer->inner_numbered = true;
        }
    }
    if (s->fn->arity && rn_p_named(rn_p_local_name(s->locals[0]), "it") != it) {
        rn_p_syntax(p, "cannot combine implicit it and numbered parameters");
        return false;
    }
    *slot = it ? 0 : (uint32_t)(name.start[1] - '1');
    *depth = 0;
    s->locals[*slot] = rn_p_local(name);
    if (*slot >= s->fn->arity) s->fn->arity = *slot + 1;
    return true;
}

bool rn_p_lookup_local(Parser *p, Token name, uint32_t *slot, uint16_t *depth) {
    if (p->failed) return false;
    uint16_t level = 0;
    for (Scope *s = p->scope; s; s = s->parent) {
        /* Implicit arguments are specific to one block. Normal named
         * parameters are lexically visible to nested blocks. */
        uint32_t first = level && s->auto_params ? 9 : 0;
        for (uint32_t i = s->fn->locals; i > first; --i) {
            Local other = s->locals[i-1];
            if (other.len == name.len && !memcmp(other.start, name.start, name.len)) {
                *slot = i - 1;
                *depth = level;
                return true;
            }
        }
        if (!captures(s)) break;
        ++level;
    }
    return false;
}

bool rn_p_resolve_local(Parser *p, Token name, uint32_t *slot, uint16_t *depth) {
    return rn_p_lookup_local(p, name, slot, depth) ||
           (!p->failed && implicit(p, name, slot, depth));
}
