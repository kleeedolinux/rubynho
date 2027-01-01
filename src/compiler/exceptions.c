#include "parser.h"

/* The presence of rescue and ensure is only known after compiling the
 * protected expression. Insert its handler without reparsing the source.
 * Edges within the body stay within it. Earlier jumps to its entry will
 * execute the new OP_TRY. */
static void protect(Parser *p, uint32_t start) {
    rn_p_insert_op(p, start, OP_TRY);
    rn_p_emit(p, OP_END_TRY, 0, 0);
}

static void reraise(Parser *p) {
    rn_p_emit(p, OP_SELF, 0, 0);
    rn_p_emit(p, OP_SWAP, 0, 0);
    rn_p_send_name(p, "raise", 1);
}

static void patch_chain(Parser *p, uint32_t head) {
    Function *fn = p->scope->fn;
    while (!p->failed && head != UINT32_MAX) {
        if (head >= fn->count) {
            rn_p_syntax(p, "invalid rescue branch");
            return;
        }
        uint32_t next = fn->code[head].a;
        rn_p_patch(p, head);
        head = next;
    }
}

/* A bare rescue catches StandardError and its subclasses. */
static void standard_error(Parser *p) {
    rn_p_emit(p, OP_DUP, 0, 0);
    rn_p_emit(p, OP_GET_CONST, rn_p_name_const(p, rn_p_spelling("StandardError")), 0);
    rn_p_emit(p, OP_SWAP, 0, 0);
    rn_p_emit(p, OP_CASE_EQ, 0, 0);
}

/* Leave the exception on the stack until a clause matches. */
static uint32_t rescue_types(Parser *p) {
    switch (p->cur.kind) {
    case TK_SEMI: case TK_NL: case TK_ASSOC: case TK_THEN:
        standard_error(p);
        return rn_p_jump(p, OP_JUMP_FALSE);
    default:
        break;
    }
    uint32_t matches = UINT32_MAX;
    do {
        rn_p_skip_nl(p);
        rn_p_emit(p, OP_DUP, 0, 0);
        rn_p_expr(p, PREC_ASSIGN);
        rn_p_emit(p, OP_SWAP, 0, 0);
        uint32_t match_type = rn_p_emit(p, OP_CASE_EQ, 0, 0);
        if (!p->failed) p->scope->fn->code[match_type].flags = 1;
        matches = rn_p_emit(p, OP_JUMP_TRUE, matches, 0);
    } while (rn_p_match(p, TK_COMMA));
    uint32_t miss = rn_p_jump(p, OP_JUMP);
    patch_chain(p, matches);
    return miss;
}

static void caught_body(Parser *p, uint32_t start, uint32_t slot, bool modifier) {
    if (p->failed) return;
    /* Keep the exception available for bare raise even when the user
     * reassigns a rescue binding. Nested rescues shadow this slot. */
    Scope *s = p->scope;
    bool outer = s->in_rescue;
    uint32_t retry = s->retry_pc;
    s->in_rescue = true;
    s->retry_pc = start;
    s->locals[slot] = rn_p_local(rn_p_spelling("<exception>"));
    rn_p_emit(p, OP_SET_LOCAL, slot, 0);
    rn_p_emit(p, OP_POP, 0, 0);
    if (modifier) {
        rn_p_skip_nl(p);
        rn_p_expr(p, PREC_ASSIGN);
    } else {
        rn_p_body(p);
    }
    s->locals[slot] = rn_p_local(rn_p_spelling("<inactive>"));
    s->in_rescue = outer;
    s->retry_pc = retry;
}

static void handlers(Parser *p, uint32_t start) {
    protect(p, start);
    uint32_t success = rn_p_jump(p, OP_JUMP);
    rn_p_patch(p, start);
    uint32_t done = UINT32_MAX;
    uint32_t slot = rn_p_declare_local(p, rn_p_spelling("<inactive>"));
    do {
        uint32_t miss = rescue_types(p);
        if (rn_p_match(p, TK_ASSOC)) {
            Token name = p->cur;
            rn_p_advance(p);
            if (!p->failed) rn_p_assign_name(p, name);
        }
        if (!rn_p_match(p, TK_THEN) && !rn_p_separators(p))
            rn_p_syntax(p, "expected a statement separator after rescue");
        if (p->failed) return;
        caught_body(p, start, slot, false);
        done = rn_p_emit(p, OP_JUMP, done, 0);
        rn_p_patch(p, miss);
    } while (rn_p_match(p, TK_RESCUE));
    reraise(p);
    rn_p_patch(p, success);
    if (rn_p_match(p, TK_ELSE)) {
        rn_p_emit(p, OP_POP, 0, 0);
        rn_p_body(p);
    }
    patch_chain(p, done);
}

/* Transfers out of an ensure region must first execute its body. Group
 * them by destination, preserving the lexical depth of a block return. */
enum { RETURN, BREAK, NEXT, LOOP_BREAK, LOOP_NEXT, REDO, RETRY, EXIT_COUNT };

typedef struct {
    uint32_t head;
    Insn action;
} Exit;

static void defer_exit(Exit *exit, Insn *ins, uint32_t at) {
    exit->action = *ins;
    *ins = (Insn){ .op=OP_JUMP, .a=exit->head, .line=ins->line };
    exit->head = at;
}

static void collect_exits(Parser *p, uint32_t start, Exit *exits) {
    Function *fn = p->scope->fn;
    Loop *loop = p->scope->loop;
    /* Pending breaks are a chain through the enclosing loop. Replace its
     * protected prefix with one break emitted after ensure. */
    while (loop && loop->breaks != UINT32_MAX && loop->breaks >= start) {
        uint32_t at = loop->breaks;
        if (at >= fn->count || (fn->code[at].a != UINT32_MAX && fn->code[at].a >= at)) {
            rn_p_syntax(p, "invalid break chain");
            return;
        }
        loop->breaks = fn->code[at].a;
        defer_exit(&exits[LOOP_BREAK], &fn->code[at], at);
    }
    for (uint32_t i = start; i < fn->count; ++i) {
        Insn *ins = &fn->code[i];
        switch (ins->op) {
        case OP_RETURN: defer_exit(&exits[RETURN], ins, i); break;
        case OP_BREAK: defer_exit(&exits[BREAK], ins, i); break;
        case OP_NEXT: defer_exit(&exits[NEXT], ins, i); break;
        case OP_JUMP:
            if (loop && ins->a == loop->condition)
                defer_exit(&exits[LOOP_NEXT], ins, i);
            else if (ins->a < start && ins->flags == 1)
                defer_exit(&exits[REDO], ins, i);
            else if (p->scope->in_rescue && ins->a == p->scope->retry_pc)
                defer_exit(&exits[RETRY], ins, i);
            break;
        default: break;
        }
    }
}

/* An ordinary exit inherits the enclosing rescue's exception, if any.
 * An exceptional exit instead binds the newly caught error for $! and raise. */
static void inherit_error(Parser *p, uint32_t slot) {
    uint32_t outer;
    uint16_t depth;
    if (rn_p_resolve_local(p, rn_p_spelling("<exception>"), &outer, &depth))
        rn_p_emit(p, OP_GET_LOCAL, outer, depth);
    else
        rn_p_emit(p, OP_NIL, 0, 0);
    rn_p_emit(p, OP_SET_LOCAL, slot, 0);
    rn_p_emit(p, OP_POP, 0, 0);
}

/* Execute one copy of ensure. Each exit path pushes a flag above its
 * value. Later paths add a false flag to earlier paths. Test in reverse
 * order to resume the pending return, exception, or normal completion. */
static void ensure_body(Parser *p, uint32_t start) {
    Exit exits[EXIT_COUNT];
    for (size_t i = 0; i < EXIT_COUNT; ++i) exits[i].head = UINT32_MAX;
    protect(p, start);
    if (p->failed) return;
    /* Unlike rescue, ensure also intercepts nonlocal block transfers. */
    p->scope->fn->code[start].flags = 1;
    collect_exits(p, start + 1, exits);
    if (p->failed) return;
    uint32_t slot = rn_p_declare_local(p, rn_p_spelling("<inactive>"));
    inherit_error(p, slot);
    rn_p_emit(p, OP_FALSE, 0, 0);
    uint32_t normal = rn_p_jump(p, OP_JUMP);
    rn_p_patch(p, start);
    rn_p_emit(p, OP_SET_LOCAL, slot, 0);
    rn_p_emit(p, OP_TRUE, 0, 0);
    rn_p_patch(p, normal);
    for (size_t i = 0; i < EXIT_COUNT; ++i) {
        if (exits[i].head == UINT32_MAX) continue;
        rn_p_emit(p, OP_FALSE, 0, 0);
        uint32_t skip = rn_p_jump(p, OP_JUMP);
        patch_chain(p, exits[i].head);
        inherit_error(p, slot);
        rn_p_emit(p, OP_TRUE, 0, 0);
        rn_p_patch(p, skip);
    }
    if (p->failed) return;
    /* retry may target a nested rescue, never one outside ensure. */
    bool outer = p->scope->in_rescue;
    p->scope->in_rescue = false;
    p->scope->locals[slot] = rn_p_local(rn_p_spelling("<exception>"));
    rn_p_body(p);
    p->scope->locals[slot] = rn_p_local(rn_p_spelling("<inactive>"));
    p->scope->in_rescue = outer;
    rn_p_emit(p, OP_POP, 0, 0);
    for (size_t i = EXIT_COUNT; i > 0; --i) {
        if (exits[i - 1].head == UINT32_MAX) continue;
        uint32_t skip = rn_p_jump(p, OP_JUMP_FALSE);
        if (i - 1 == LOOP_BREAK) {
            Loop *loop = p->scope->loop;
            loop->breaks = rn_p_emit(p, OP_JUMP, loop->breaks, 0);
        } else {
            uint32_t at = rn_p_emit(p, OP_RETURN, 0, 0);
            if (!p->failed) p->scope->fn->code[at] = exits[i - 1].action;
        }
        rn_p_patch(p, skip);
    }
    uint32_t done = rn_p_jump(p, OP_JUMP_FALSE);
    /* The VM leaves an exception untouched and resumes pending nonlocal
     * transfers identified by a nil marker above their rooted operands. */
    uint32_t resume = rn_p_emit(p, OP_END_TRY, 0, 0);
    if (!p->failed) p->scope->fn->code[resume].flags = 1;
    reraise(p);
    rn_p_patch(p, done);
}

void rn_p_begin_expr(Parser *p) {
    uint32_t start = rn_p_pc(p);
    rn_p_body(p);
    if (rn_p_match(p, TK_RESCUE)) handlers(p, start);
    if (rn_p_match(p, TK_ENSURE)) ensure_body(p, start);
    rn_p_expect(p, TK_END);
}

void rn_p_rescue_modifier(Parser *p, uint32_t start) {
    protect(p, start);
    uint32_t done = rn_p_jump(p, OP_JUMP);
    rn_p_patch(p, start);
    standard_error(p);
    uint32_t caught = rn_p_jump(p, OP_JUMP_TRUE);
    reraise(p);
    rn_p_patch(p, caught);
    uint32_t slot = rn_p_declare_local(p, rn_p_spelling("<inactive>"));
    caught_body(p, start, slot, true);
    rn_p_patch(p, done);
}
