#include "trace.h"

/* AAPCS64 leaf, little endian. x0 slots, x1 limit, x2 committed count,
 * x3-x6 scratch. Cache locals, constants and then temps in x7-x17. */
enum { FIRST_REG = 7, LAST_REG = 17 };
_Static_assert(FIRST_REG + J_LOCALS <= LAST_REG + 1, "all locals must fit");
_Static_assert(J_TEMP == J_LOCALS + J_CONST, "input slot layout mismatch");
/* At most two loads, four instructions for checked multiply and a spill
 * per op. Allow for prologue, input loads, commit, loop and exit stores. */
_Static_assert((12 + 3 * J_LOCALS + J_CONST + 7 * J_MAX_OPS) * 4 <= J_CODE,
               "A64 code buffer too small");
_Static_assert(J_CODE < (1 << 20), "A64 conditional branch out of range");

typedef struct {
    uint32_t words[J_CODE / 4];
    unsigned reg[J_SLOTS];
    unsigned count;
} Arm;

static unsigned source(Arm *a, unsigned slot, unsigned scratch)
{
    if (a->reg[slot]) return a->reg[slot];
    a->words[a->count++] = 0xf9400000u | (slot << 10) | scratch; /* ldr */
    return scratch;
}

static uint32_t move(unsigned dst, unsigned src)
{
    return 0xaa0003e0u | (src << 16) | dst;
}

static uint32_t offset(unsigned from, unsigned to)
{
    return ((to - from) & 0x7ffffu) << 5; /* signed imm19 in words */
}

size_t j_arm64(const JTrace *t, uint8_t code[J_CODE])
{
    if (!code || !t || t->branch || t->array || t->receiver || !j_valid(t)) return 0;
    Arm a = {0};
    unsigned exits[J_MAX_OPS], nexits = 0;
    unsigned next = FIRST_REG;
    a.words[a.count++] = 0xd503245fu; /* bti c */
    a.words[a.count++] = 0xaa1f03e2u; /* mov x2, xzr */
    const unsigned zero = a.count;
    a.words[a.count++] = 0xb4000001u; /* cbz x1, return */
    for (unsigned i = 0; i < J_SLOTS && next <= LAST_REG; ++i) {
        if ((i < J_LOCALS && i >= t->nlocals) ||
            (i >= J_LOCALS && i < J_TEMP && i >= J_LOCALS + t->nconstants))
            continue;
        a.reg[i] = next++;
        if (i < J_TEMP)
            a.words[a.count++] = 0xf9400000u | (i << 10) | a.reg[i];
    }

    const unsigned head = a.count;
    for (unsigned i = 0; i < t->nops; ++i) {
        const JOp op = t->ops[i];
        const unsigned left = source(&a, op.lhs, 3);
        const unsigned right = op.op == OP_SET_LOCAL ? 0 : source(&a, op.rhs, 4);
        const uint32_t args = (right << 16) | (left << 5);
        unsigned cc = 0;
        switch (op.op) {
        case OP_EQ: cc = 1; break;  /* exit NE */
        case OP_NE: cc = 0; break;
        case OP_LT: cc = 10; break;
        case OP_LE: cc = 12; break;
        case OP_GT: cc = 13; break;
        case OP_GE: cc = 11; break;
        case OP_AND: case OP_OR: case OP_XOR:
        case OP_ADD: case OP_SUB: case OP_MUL: case OP_SET_LOCAL: {
            const unsigned dst = a.reg[op.dst] ? a.reg[op.dst] : 5;
            if (op.op == OP_SET_LOCAL) {
                a.words[a.count++] = move(dst, left);
            } else if (op.op == OP_AND || op.op == OP_OR || op.op == OP_XOR) {
                uint32_t logic = op.op == OP_AND ? 0x8a000000u :
                                 op.op == OP_OR  ? 0xaa000000u : 0xca000000u;
                a.words[a.count++] = logic | args | dst;
            } else {
                if (op.op == OP_MUL) {
                    /* Product fits iff high half equals sign extension of low. */
                    a.words[a.count++] = 0x9b407c06u | args;       /* smulh */
                    a.words[a.count++] = 0x9b007c00u | args | dst; /* mul */
                    a.words[a.count++] = 0xeb80fcdfu | (dst << 16);
                    cc = 1; /* NE */
                } else {
                    const uint32_t addsub = op.op == OP_ADD ? 0xab000000u : 0xeb000000u;
                    a.words[a.count++] = addsub | args | dst;
                    cc = 6; /* VS */
                }
                exits[nexits++] = a.count;
                a.words[a.count++] = 0x54000000u | cc;
            }
            if (!a.reg[op.dst])
                a.words[a.count++] = 0xf9000000u | ((uint32_t)op.dst << 10) | dst;
            continue;
        }
        default: return 0;
        }
        a.words[a.count++] = 0xeb00001fu | args; /* cmp */
        exits[nexits++] = a.count;
        a.words[a.count++] = 0x54000000u | cc;
    }

    /* Commit only after all guards passed. Temp and local registers are
     * disjoint, so updates are simultaneous even when swapping locals. */
    for (unsigned i = 0; i < t->nlocals; ++i) {
        unsigned out = t->output[i];
        if (!out) continue;
        a.words[a.count++] = a.reg[out] ? move(a.reg[i], a.reg[out])
                                       : 0xf9400000u | (out << 10) | a.reg[i];
    }
    a.words[a.count++] = 0x91000442u; /* add x2, x2, #1 */
    a.words[a.count++] = 0xeb01005fu; /* cmp x2, x1 */
    a.words[a.count] = 0x54000003u | offset(a.count, head); /* b.lo */
    ++a.count;
    for (unsigned i = 0; i < nexits; ++i)
        a.words[exits[i]] |= offset(exits[i], a.count);
    for (unsigned i = 0; i < t->nlocals; ++i)
        if (t->output[i])
            a.words[a.count++] = 0xf9000000u | (i << 10) | a.reg[i];
    a.words[zero] |= offset(zero, a.count);
    a.words[a.count++] = 0xaa0203e0u; /* mov x0, x2 */
    a.words[a.count++] = 0xd65f03c0u; /* ret */

    for (unsigned i = 0; i < a.count; ++i)
        for (unsigned b = 0; b < 4; ++b)
            code[4 * i + b] = (uint8_t)(a.words[i] >> (8 * b));
    return 4 * a.count;
}
