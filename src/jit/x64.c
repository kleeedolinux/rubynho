#include "trace.h"

/* SysV AMD64 leaf function. rax counts completed iterations, rsi is the
 * limit, rcx holds the current value. Bias rdi by 128 so all slot accesses
 * can use signed 8-bit displacements. All branches target earlier labels. */
typedef struct {
    uint8_t *code;
    size_t n;
    uint8_t reg[J_SLOTS];
} X64;

static void byte(X64 *b, uint8_t x)
{
    if (b->n < J_CODE) b->code[b->n++] = x;
    else b->n = J_CODE + 1;
}

static void operand(X64 *b, uint8_t opcode, uint8_t index, uint8_t reg)
{
    byte(b, reg >= 8 ? 0x49 : 0x48); /* REX.W and optional REX.B */
    if (opcode == 0xaf) byte(b, 0x0f); /* two-operand imul */
    byte(b, opcode);
    if (reg) {
        byte(b, (uint8_t)(0xc8 | (reg & 7))); /* rcx,reg */
    } else {
        byte(b, 0x4f); /* rcx, [rdi+disp8] */
        byte(b, (uint8_t)(8 * index - 128));
    }
}

static void slot(X64 *b, uint8_t opcode, uint8_t index)
{
    operand(b, opcode, index, b->reg[index]);
}

static void branch(X64 *b, uint8_t condition, size_t target)
{
    byte(b, 0x0f);
    byte(b, condition);
    uint32_t delta = (uint32_t)target - (uint32_t)(b->n + 4);
    for (unsigned shift = 0; shift < 32; shift += 8)
        byte(b, (uint8_t)(delta >> shift));
}

size_t j_x64(const JTrace *t, uint8_t code[J_CODE])
{
    _Static_assert(J_SLOTS <= 32, "disp8 must reach all slots");
    if (!code || !t || t->branch || t->array || t->receiver || !j_valid(t)) return 0;
    X64 b = { .code = code };
    const uint8_t prefix[] = {
        0xf3, 0x0f, 0x1e, 0xfa, /* endbr64 */
        0x31, 0xc0,             /* xor eax,eax */
        0x48, 0x81, 0xc7, 0x80, 0, 0, 0, /* add rdi,128 */
        0x48, 0x85, 0xf6,       /* test rsi,rsi */
        0x75, 0x01,             /* jne setup */
        0xc3                    /* exit: ret */
    };
    for (size_t i = 0; i < sizeof prefix; ++i) byte(&b, prefix[i]);
    const size_t stop = b.n - 1;

    /* Cache up to two loop-carried variables and the first temporaries in
     * caller-saved registers. Write through to memory at each commit, so
     * every side exit can use the same single ret instruction. */
    const uint8_t regs[] = { 2, 8, 9, 10, 11 }; /* rdx, r8-r11 */
    size_t used = 0;
    for (uint8_t i = 0; i < t->nlocals && used < 2; ++i) {
        if (!t->output[i]) continue;
        operand(&b, 0x8b, i, 0);
        b.reg[i] = regs[used++];
        slot(&b, 0x89, i);
    }
    for (size_t i = J_TEMP; i < J_SLOTS && used < sizeof regs; ++i)
        b.reg[i] = regs[used++];

    const size_t loop = b.n;
    for (size_t i = 0; i < t->nops; ++i) {
        JOp op = t->ops[i];
        slot(&b, 0x8b, op.lhs); /* mov rcx,[lhs] */
        uint8_t fail = 0;
        switch (op.op) {
        case OP_EQ: fail = 0x85; break; /* jne */
        case OP_NE: fail = 0x84; break; /* je */
        case OP_LT: fail = 0x8d; break; /* jge */
        case OP_LE: fail = 0x8f; break; /* jg */
        case OP_GT: fail = 0x8e; break; /* jle */
        case OP_GE: fail = 0x8c; break; /* jl */
        case OP_ADD: slot(&b, 0x03, op.rhs); break;
        case OP_SUB: slot(&b, 0x2b, op.rhs); break;
        case OP_MUL: slot(&b, 0xaf, op.rhs); break;
        case OP_AND: slot(&b, 0x23, op.rhs); break;
        case OP_OR: slot(&b, 0x0b, op.rhs); break;
        case OP_XOR: slot(&b, 0x33, op.rhs); break;
        case OP_SET_LOCAL: break;
        default: return 0;
        }
        if (fail) {
            slot(&b, 0x3b, op.rhs); /* cmp rcx,[rhs] */
            branch(&b, fail, stop);
        } else {
            if (op.op == OP_ADD || op.op == OP_SUB || op.op == OP_MUL)
                branch(&b, 0x80, stop); /* jo */
            slot(&b, 0x89, op.dst);
        }
    }
    /* Commit only after every guard and overflow check has passed. */
    for (uint8_t i = 0; i < t->nlocals; ++i) {
        if (!t->output[i]) continue;
        slot(&b, 0x8b, t->output[i]);
        if (b.reg[i]) slot(&b, 0x89, i);
        operand(&b, 0x89, i, 0);
    }
    byte(&b, 0x48); byte(&b, 0xff); byte(&b, 0xc0); /* inc rax */
    byte(&b, 0x48); byte(&b, 0x39); byte(&b, 0xf0); /* cmp rax,rsi */
    branch(&b, 0x82, loop); /* jb */
    byte(&b, 0xc3);
    return b.n <= J_CODE ? b.n : 0;
}
