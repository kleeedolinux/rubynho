#include "bytecode/format.h"
#include "vm/vm.h"

/* Index links are pc + 1, with zero meaning no link. UINT32_MAX is
 * reserved for an unseen instruction (count is strictly smaller).
 * Stack heights and loop slots are both bounded by RN_STACK_MAX. */
typedef struct {
    uint32_t next;
    uint16_t height, loop;
} VerifyPoint;

/* Only functions containing OP_TRY need a region map. */
typedef struct { uint32_t handler, ensure, redirect; } VerifyRegion;

typedef struct {
    uint32_t begin, end;
} VerifyMark;

typedef struct VerifyScope {
    const struct VerifyScope *parent;
    const Function *fn;
    VerifyPoint *points;
    VerifyRegion *regions;
    VerifyMark *marks;
    unsigned char *used;
    uint32_t work;
} VerifyScope;

static bool verify_fn(rn_State *, const Function *, const VerifyScope *, unsigned);

static bool verify_pool(rn_State *L, Value v) {
    switch (v.type) {
    case RN_NIL: case RN_BOOL: case RN_INTEGER: case RN_FLOAT: return true;
    case RN_CLASS: return v.as.klass && v.as.klass == L->object_class;
    case RN_BIGINT: case RN_FUNCTION: return v.as.obj && v.as.obj->type == v.type;
    case RN_STRING: case RN_SYMBOL:
        return v.as.str && v.as.str->obj.type == RN_STRING && v.as.str->data;
    default: return false;
    }
}

static bool verify_args(uint32_t count, unsigned flags, unsigned mask) {
    return count <= RN_STACK_MAX && !(flags & ~mask) &&
           !((flags & RN_CALL_KEYWORDS) && (flags & 1)) &&
           (!(flags & 2) || count == 1) &&
           (!(flags & (RN_CALL_KEYWORDS | 1)) || count);
}

/* Check encodings even in unreachable code (e.g. the operand of defined?).
 * Only closures may refer to lexical parents. A function constant must be
 * owned by exactly one instruction and must never escape via OP_CONST. */
static bool verify_encoding(rn_State *L, const VerifyScope *s, uint32_t pc, unsigned level) {
    const Function *fn = s->fn;
    Insn op = fn->code[pc];
    uint32_t a = op.a;
    unsigned b = op.b, flags = op.flags;
    bool plain = !flags && !b;
    Value k = a < fn->const_count ? fn->constants[a] : rn_nil();
    bool name = k.type == RN_SYMBOL && k.as.str->len;
    switch (op.op) {
    case OP_CONST: return plain && a < fn->const_count && k.type != RN_FUNCTION;
    case OP_GET_LOCAL: case OP_SET_LOCAL:
        if (flags || b > level || !rn_charge(L, b)) return false;
        while (b--) {
            s = s->parent;
            if (!s) return false;
        }
        return a < s->fn->locals && !s->marks[a].begin;
    case OP_MARK_STACK: return plain && a < fn->locals;
    case OP_PATTERN_KEY:
        /* A missing hash key can be the empty symbol. */
        return k.type == RN_SYMBOL && !flags && b >= 2 && !(b & 1u) && b < RN_STACK_MAX;
    case OP_DECONSTRUCT:
        if (!name || flags > RN_PATTERN_KEYS || (flags != RN_PATTERN_KEYS && b) ||
            b > fn->const_count - a - 1 ||
            !rn_name_is(k.as.str, flags ? "deconstruct_keys" : "deconstruct") ||
            !rn_charge(L, b)) return false;
        for (size_t i = 1; i <= b; ++i)
            if (fn->constants[a + i].type != RN_SYMBOL) return false;
        return true;
    case OP_GET_CONST: return name && ((!flags && b <= 1) || (flags == 2 && !b));
    case OP_GET_GLOBAL: case OP_GET_SCOPED_CONST:
        return name && !b && (flags == 0 || flags == 2);
    case OP_GET_IVAR: return name && ((!b && flags <= 3) || (b == 1 && flags == 1));
    case OP_SET_IVAR: return name && !b && flags <= 1;
    case OP_SET_GLOBAL: case OP_SET_CONST: return name && plain;
    case OP_CASE_EQ: return !a && !b && flags <= 1;
    case OP_DUP_N: return plain && a && a <= RN_STACK_MAX / 2;
    case OP_ARRAY: return plain && a <= RN_STACK_MAX;
    case OP_HASH: return plain && a <= RN_STACK_MAX / 2;
    case OP_RANGE: return plain && a <= 1;
    case OP_JUMP:
        return a < fn->count && b <= fn->locals &&
               (b ? flags <= 2 : !flags || (flags == 1 && s->parent));
    case OP_JUMP_TRUE: case OP_JUMP_FALSE: return plain && a < fn->count;
    case OP_JUMP_ARG_GIVEN:
        return !flags && a > pc && a < fn->count && b >= fn->min_arity - fn->post_count &&
               b < fn->arity - fn->post_count - (unsigned)fn->has_rest;
    case OP_TRY: return !b && flags <= 1 && a > pc + 1 && a < fn->count;
    case OP_END_TRY: return !a && !b && flags <= 1;
    case OP_RETURN:
        if (plain) return !a;
        if (a || flags != 1 || !b || b > level || !rn_charge(L, b)) return false;
        while (b--) {
            if (!s->fn->block || !s->parent) return false;
            s = s->parent;
        }
        return !s->fn->block;
    case OP_BREAK: case OP_NEXT: return s->parent && plain && !a;
    case OP_SEND: case OP_SEND_BLOCK:
        return name && verify_args(b, flags, RN_CALL_KEYWORDS | 2u | (op.op == OP_SEND));
    case OP_YIELD: return !b && verify_args(a, flags, RN_CALL_KEYWORDS | 2u);
    case OP_SUPER:
        return b <= 1 && (!b || !a) && verify_args(a, flags, RN_CALL_KEYWORDS | 2u | 4u);
    case OP_CLOSURE: case OP_DEF: case OP_CLASS: {
        if (k.type != RN_FUNCTION || s->used[a] || b > 1) return false;
        s->used[a] = 1;
        const Function *child = k.as.fn;
        if (op.op == OP_CLOSURE) {
            if (!plain || !fn->captures) return false;
        } else {
            if (child->block) return false;
            if (op.op == OP_DEF ? flags != 0 :
                flags > 3 || (b && (flags & 2)) || child->arity ||
                child->keywords || child->reject_keywords)
                return false;
        }
        return verify_fn(L, child, op.op == OP_CLOSURE ? s : NULL, level + 1);
    }
    case OP_NIL: case OP_TRUE: case OP_FALSE: case OP_SELF: case OP_GET_BLOCK:
    case OP_POP: case OP_DUP: case OP_SWAP:
    case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD: case OP_POW:
    case OP_NEG: case OP_NOT: case OP_BNOT: case OP_EQ: case OP_NE: case OP_LT:
    case OP_LE: case OP_GT: case OP_GE: case OP_CMP: case OP_AND: case OP_OR:
    case OP_XOR: case OP_SHL: case OP_SHR:
        return plain && !a;
    default: return false;
    }
}

/* ensure shares a single body across normal, exceptional and deferred exits.
 * A deferred return, break, next, redo or retry sets a true flag instead of
 * supplying the other pending values. Pair its prologue with the reverse-order
 * dispatch guard. Check the body on the ordinary path and the saved operand
 * height at the actual exit, avoiding a spurious merge of unlike stacks. */
static bool verify_exits(VerifyScope *s, uint32_t start, uint32_t resume) {
    const Insn *code = s->fn->code;
    uint32_t i = code[start].a;
    if (resume <= i + 1 || code[i].op != OP_SET_LOCAL || code[i+1].op != OP_TRUE)
        return false;
    uint32_t guard = resume - 1;
    if (code[guard].op != OP_JUMP_FALSE) return false;
    for (i += 2; i < guard && guard - i >= 8 && code[i].op == OP_FALSE &&
         code[i+1].op == OP_JUMP && code[i+1].a == i+6; i += 6) {
        guard -= 2;
        Op exit = (Op)code[guard+1].op;
        if ((code[i+2].op != OP_NIL && code[i+2].op != OP_GET_LOCAL) ||
            code[i+3].op != OP_SET_LOCAL || code[i+4].op != OP_POP ||
            code[i+5].op != OP_TRUE || code[guard].op != OP_JUMP_FALSE ||
            code[guard].a != guard+2 || (exit != OP_RETURN && exit != OP_BREAK &&
            exit != OP_NEXT && exit != OP_JUMP)) return false;
        s->regions[i+2].redirect = guard+1;
        s->regions[guard].redirect = guard+2;
    }
    return true;
}

/* Save loop marks in dedicated local slots. Their live intervals include
 * the back edge to the instruction immediately after the mark. */
static bool verify_regions(rn_State *L, VerifyScope *s, unsigned level) {
    const Function *fn = s->fn;
    for (uint32_t i = 0; i < fn->count; ++i) {
        Insn op = fn->code[i];
        if (op.op == OP_MARK_STACK) {
            if (op.a >= fn->locals || op.a < fn->arity + fn->keywords ||
                s->marks[op.a].begin) return false;
            s->marks[op.a].begin = i + 1;
        } else if (op.op == OP_JUMP && op.b) {
            if (op.b > fn->locals || !s->marks[op.b - 1].begin) return false;
            s->marks[op.b - 1].end = i;
        } else if (op.op == OP_JUMP && op.a && op.a <= i &&
                   fn->code[op.a - 1].op == OP_MARK_STACK) {
            s->marks[fn->code[op.a - 1].a].end = i;
        }
    }
    uint32_t handler = 0, ensure = 0, loop = 0;
    unsigned depth = 0;
    for (uint32_t i = 0; i < fn->count; ++i) {
        if (!verify_encoding(L, s, i, level))
            return rn_fail(L, RN_BYTECODE, "invalid instruction at %u", i);
        Insn op = fn->code[i];
        while (loop && i > s->marks[loop - 1].end)
            loop = s->points[s->marks[loop - 1].begin - 1].loop;
        s->points[i] = (VerifyPoint){.next=UINT32_MAX, .loop=(uint16_t)loop};
        if (s->regions) s->regions[i] = (VerifyRegion){handler, ensure, 0};
        if (handler && i >= fn->code[handler - 1].a) return false;
        if (op.op == OP_MARK_STACK) {
            uint32_t end = s->marks[op.a].end;
            if (end <= i || (loop && end > s->marks[loop - 1].end)) return false;
            loop = op.a + 1;
        } else if (op.op == OP_TRY) {
            if (++depth > VM_MAX_RESCUE || (handler && op.a >= fn->code[handler - 1].a))
                return false;
            handler = i + 1;
            if (op.flags) ensure = handler;
        } else if (op.op == OP_END_TRY) {
            if (op.flags) {
                if (!ensure || !verify_exits(s, ensure - 1, i)) return false;
                ensure = s->regions[ensure - 1].ensure;
            } else {
                if (!handler) return false;
                handler = s->regions[handler - 1].handler;
                --depth;
            }
        }
    }
    for (size_t i = 0; i < fn->const_count; ++i)
        if (fn->constants[i].type == RN_FUNCTION && !s->used[i]) return false;
    return !handler && !ensure;
}

static bool verify_edge(VerifyScope *s, uint32_t from, uint32_t to,
                        uint32_t height, uint32_t handler) {
    if (to >= s->fn->count || height > RN_STACK_MAX) return false;
    VerifyPoint *p = &s->points[to];
    if (s->regions && s->regions[to].handler != handler) return false;
    if (p->loop) {
        VerifyMark m = s->marks[p->loop - 1];
        if (from < m.begin - 1 || from > m.end) return false;
    }
    if (p->next != UINT32_MAX) return p->height == height;
    p->height = (uint16_t)height;
    p->next = s->work;
    s->work = to + 1;
    return true;
}

/* An exception resumes with one visible operand above the saved depth.
 * Keep operands below the entry depth inaccessible throughout the handler.
 * Dynamic splat lengths and ensure's private unwind slots stay VM-checked. */
static bool verify_flow(VerifyScope *s) {
    const Function *fn = s->fn;
    if (!verify_edge(s, 0, 0, 0, 0)) return false;
    while (s->work) {
        uint32_t i = s->work - 1;
        VerifyPoint p = s->points[i];
        s->work = p.next;
        Insn op = fn->code[i];
        VerifyRegion region = s->regions ? s->regions[i] : (VerifyRegion){0};
        uint32_t h = p.height, handler = region.handler, floor = 0;
        if (handler) {
            if (s->points[handler - 1].next == UINT32_MAX) return false;
            floor = s->points[handler - 1].height;
        }
        if (region.ensure) {
            VerifyPoint start = s->points[region.ensure - 1];
            if (start.next == UINT32_MAX) return false;
            if (start.height > floor) floor = start.height;
        }
        uint32_t need = 0, give = 1;
        switch (op.op) {
        case OP_POP: case OP_JUMP_TRUE: case OP_JUMP_FALSE: need = 1; give = 0; break;
        case OP_DUP: need = 1; give = 2; break;
        case OP_DUP_N: need = op.a; give = need * 2; break;
        case OP_SWAP: need = give = 2; break;
        case OP_PATTERN_KEY: need = op.b + 1u; give = op.b; break;
        case OP_DECONSTRUCT:
        case OP_NEG: case OP_NOT: case OP_BNOT: case OP_GET_SCOPED_CONST:
        case OP_SET_GLOBAL: case OP_SET_IVAR: case OP_SET_CONST: case OP_SET_LOCAL:
        case OP_RETURN: case OP_NEXT: case OP_BREAK: need = 1; break;
        case OP_ARRAY: need = op.a; break;
        case OP_HASH: need = op.a * 2; break;
        case OP_RANGE: need = 2; break;
        case OP_SEND: case OP_SEND_BLOCK: need = op.b + 1u + (op.op == OP_SEND_BLOCK); break;
        case OP_YIELD: case OP_SUPER: need = op.a + ((op.flags & 4u) != 0); break;
        case OP_CLASS: need = 1u + (op.flags & 1u); break;
        case OP_DEF: need = op.b; break;
        case OP_MARK_STACK: case OP_JUMP: case OP_JUMP_ARG_GIVEN: give = 0; break;
        case OP_TRY:
            if (!verify_edge(s, i, op.a, h + 1, handler)) return false;
            handler = i + 1;
            give = 0;
            break;
        case OP_END_TRY:
            if (op.flags) need = 1;
            else {
                handler = s->regions[handler - 1].handler;
                give = 0;
            }
            break;
        default:
            if (op.op >= OP_ADD && op.op <= OP_SHR) need = 2;
        }
        if (h < floor || h - floor < need) return false;
        h = h - need + give;
        if (op.op == OP_RETURN || op.op == OP_BREAK || op.op == OP_NEXT) continue;
        if (op.op == OP_JUMP || op.op == OP_JUMP_TRUE ||
            op.op == OP_JUMP_FALSE || op.op == OP_JUMP_ARG_GIVEN) {
            uint32_t target_h = h;
            if (op.op == OP_JUMP && op.b) {
                VerifyMark m = s->marks[op.b - 1];
                if (s->points[m.begin - 1].next == UINT32_MAX) return false;
                uint32_t base = s->points[m.begin - 1].height;
                if (base > h || (op.flags == 2 && base == h)) return false;
                target_h = base + (op.flags == 2);
            }
            uint32_t active = handler;
            uint32_t target = op.a;
            if (op.op == OP_JUMP && s->regions && s->regions[target].redirect &&
                fn->code[target].op != OP_JUMP_FALSE)
                target = s->regions[target].redirect;
            while (active && (target < active || target >= fn->code[active - 1].a))
                active = s->regions[active - 1].handler;
            if (!verify_edge(s, i, target, target_h, active)) return false;
            if (op.op == OP_JUMP || region.redirect) continue;
        }
        if (!verify_edge(s, i, i + 1, h, handler)) return false;
    }
    return true;
}

static bool verify_fn(rn_State *L, const Function *fn, const VerifyScope *parent,
                      unsigned level) {
    if (!fn || level > RN_PARSE_DEPTH || fn->obj.type != RN_FUNCTION ||
        !fn->name || fn->name->obj.type != RN_STRING || !fn->name->len ||
        !fn->source || fn->source->obj.type != RN_STRING ||
        !fn->count || !fn->code || fn->count >= UINT32_MAX ||
        (fn->const_count && !fn->constants) || fn->const_count > UINT32_MAX ||
        fn->locals > RN_STACK_MAX || fn->arity > fn->locals ||
        fn->min_arity > fn->arity || fn->post_count > fn->min_arity ||
        (fn->has_rest && fn->min_arity == fn->arity) ||
        (fn->keywords && (fn->arity == fn->locals || fn->reject_keywords)) ||
        (fn->keyword_required && !fn->keywords)) return false;
    if (!rn_charge(L, 3 * (uint64_t)fn->count + fn->const_count + fn->locals)) return false;
    for (size_t i = 0; i < fn->const_count; ++i)
        if (!verify_pool(L, fn->constants[i])) return false;
    bool handlers = false;
    for (size_t i = 0; i < fn->count; ++i) {
        if (fn->code[i].op == OP_TRY) {
            handlers = true;
            break;
        }
    }
    size_t stride = sizeof(VerifyPoint) + (handlers ? sizeof(VerifyRegion) : 0);
    size_t marks = fn->locals * sizeof(VerifyMark);
    if (fn->const_count > SIZE_MAX - marks ||
        fn->count > (SIZE_MAX - marks - fn->const_count) / stride) return false;
    size_t bytes = fn->count * stride + marks + fn->const_count;
    VerifyPoint *points = rn_resize(L, NULL, 0, bytes);
    if (!points) return false;
    VerifyRegion *regions = handlers ? (VerifyRegion *)(points + fn->count) : NULL;
    VerifyMark *slots = (VerifyMark *)((unsigned char *)points + stride * fn->count);
    unsigned char *used = (unsigned char *)(slots + fn->locals);
    memset(slots, 0, marks + fn->const_count);
    VerifyScope scope = {parent, fn, points, regions, slots, used, 0};
    bool ok = verify_regions(L, &scope, level) && verify_flow(&scope);
    rn_resize(L, points, bytes, 0);
    return ok;
}

bool rn_verify_bytecode(rn_State *L, const Function *fn) {
    if (!L || L->status != RN_OK) return false;
    if (!fn || fn->block || fn->arity || fn->keywords || fn->reject_keywords ||
        !verify_fn(L, fn, NULL, 0))
        return rn_fail(L, RN_BYTECODE, "invalid bytecode or inconsistent control flow");
    return true;
}
