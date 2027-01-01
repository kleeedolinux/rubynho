#include "parser.h"

/* Parse through the normal expression grammar so declarations still
 * introduce locals, but do not evaluate arguments or assignments. */
void rn_p_defined(Parser *p) {
    bool parens = rn_p_match(p, TK_LPAREN);
    rn_p_skip_nl(p);
    Token first = p->cur;
    uint32_t skip = rn_p_jump(p, OP_JUMP);
    uint32_t start = rn_p_pc(p);
    rn_p_expr(p, PREC_ASSIGN);
    if (parens) {
        rn_p_skip_nl(p);
        rn_p_expect(p, TK_RPAREN);
    }
    if (p->failed) return;
    rn_p_patch(p, skip);
    Function *fn = p->scope->fn;
    if (start >= fn->count) {
        rn_p_syntax(p, "empty defined? operand");
        return;
    }
    Insn last = fn->code[fn->count - 1];
    Insn recv = fn->code[start];
    uint32_t absent = UINT32_MAX;
    bool probe = false;
    const char *label = "expression";

    switch (last.op) {
    case OP_NIL: label = first.kind == TK_GVAR ? "global-variable" : "nil"; break;
    case OP_TRUE: label = "true"; break;
    case OP_FALSE: label = "false"; break;
    case OP_SELF: label = "self"; break;
    case OP_GET_LOCAL:
        label = first.kind == TK_GVAR ? "global-variable" : "local-variable";
        break;
    case OP_SET_LOCAL: case OP_SET_GLOBAL: case OP_SET_IVAR: case OP_SET_CONST:
        label = "assignment";
        break;
    case OP_GET_GLOBAL: case OP_GET_IVAR: case OP_GET_CONST: {
        label = last.op == OP_GET_CONST ? "constant" :
                last.op == OP_GET_GLOBAL ? "global-variable" :
                (last.flags & 1) ? "class variable" : "instance-variable";
        uint32_t at = rn_p_emit(p, (Op)last.op, last.a, 0);
        if (!p->failed) fn->code[at].flags = (uint8_t)(last.flags | 2);
        probe = true;
        break;
    }
    case OP_GET_SCOPED_CONST:
        label = "constant";
        if (fn->count == (size_t)start + 2 &&
            (recv.op == OP_GET_CONST || recv.op == OP_CONST)) {
            if (recv.op == OP_GET_CONST) {
                uint32_t at = rn_p_emit(p, OP_GET_CONST, recv.a, 0);
                if (!p->failed) fn->code[at].flags = 2;
                absent = rn_p_jump(p, OP_JUMP_FALSE);
            }
            rn_p_emit(p, (Op)recv.op, recv.a, recv.b);
            uint32_t at = rn_p_emit(p, OP_GET_SCOPED_CONST, last.a, 0);
            if (!p->failed) fn->code[at].flags = 2;
            probe = true;
        }
        break;
    case OP_YIELD:
        label = "yield";
        rn_p_emit(p, OP_GET_BLOCK, 0, 0);
        probe = true;
        break;
    case OP_SEND: case OP_SEND_BLOCK:
        if (last.flags & 1) {
            label = "assignment";
            break;
        }
        label = "method";
        /* A simple receiver needs only its first load. For a compound
         * receiver, never execute an arbitrary prefix of the expression. */
        if (first.kind == TK_LBRACKET || first.kind == TK_LBRACE) {
            rn_p_emit(p, first.kind == TK_LBRACKET ? OP_ARRAY : OP_HASH, 0, 0);
            probe = true;
        } else if (recv.op == OP_SELF || recv.op == OP_GET_LOCAL || recv.op == OP_CONST ||
                   recv.op == OP_NIL || recv.op == OP_TRUE || recv.op == OP_FALSE ||
                   recv.op == OP_GET_CONST || recv.op == OP_GET_GLOBAL ||
                   (recv.op == OP_GET_IVAR && !recv.flags)) {
            if (recv.op == OP_GET_CONST) {
                uint32_t at = rn_p_emit(p, OP_GET_CONST, recv.a, 0);
                if (!p->failed) fn->code[at].flags = 2;
                absent = rn_p_jump(p, OP_JUMP_FALSE);
            }
            rn_p_emit(p, (Op)recv.op, recv.a, recv.b);
            probe = true;
        }
        if (probe) {
            rn_p_emit(p, OP_CONST, last.a, 0);
            if (recv.op == OP_SELF) rn_p_emit(p, OP_TRUE, 0, 0);
            rn_p_send_name(p, "respond_to?", recv.op == OP_SELF ? 2 : 1);
        }
        break;
    default:
        if (last.op >= OP_ADD && last.op <= OP_SHR) label = "method";
        break;
    }
    uint32_t missing = probe ? rn_p_jump(p, OP_JUMP_FALSE) : 0;
    Value text = rn_str(p->L, label, strlen(label));
    rn_p_emit(p, OP_CONST, rn_p_constant(p, text), 0);
    if (probe) {
        uint32_t done = rn_p_jump(p, OP_JUMP);
        rn_p_patch(p, missing);
        if (absent != UINT32_MAX) rn_p_patch(p, absent);
        rn_p_emit(p, OP_NIL, 0, 0);
        rn_p_patch(p, done);
    }
}
