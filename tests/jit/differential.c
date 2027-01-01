#include "jit/trace.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t seed = 0x5a2b8321u;

static unsigned pick(unsigned n)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}

static uint8_t operand(const JTrace *t, unsigned temps)
{
    unsigned i = pick(t->nlocals + t->nconstants + temps);
    if (i < t->nlocals) return (uint8_t)i;
    i -= t->nlocals;
    if (i < t->nconstants) return (uint8_t)(J_LOCALS + i);
    return (uint8_t)(J_TEMP + i - t->nconstants);
}

static int64_t sample(unsigned trial)
{
    static const int64_t edges[] = {
        INT64_MIN, INT64_MIN + 1, -3037000500, -1, 0, 1, 3037000500, INT64_MAX - 1, INT64_MAX
    };
    return trial % 3 ? (int64_t)pick(9) - 4 : edges[pick(sizeof edges / sizeof *edges)];
}

/* Vary register pressure, spill locations and guard position. Each
 * instruction can use only input slots and previously defined temps. */
static JTrace generate(unsigned index)
{
    static const uint8_t guards[] = {OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE};
    static const uint8_t arithmetic[] = {OP_ADD, OP_SUB, OP_MUL, OP_SET_LOCAL, OP_AND, OP_OR, OP_XOR};
    JTrace t = {0};
    t.nlocals = (uint8_t)(1 + pick(J_LOCALS));
    t.nconstants = (uint8_t)pick(J_CONST + 1);
    for (unsigned i = 0; i < t.nconstants; ++i)
        t.constants[i] = sample(index + i);
    unsigned count = 1 + pick(J_SLOTS - J_TEMP);
    unsigned guard = pick(count + 1);
    for (unsigned i = 0; i <= count; ++i) {
        if (guard == i) {
            uint8_t op = guards[index % sizeof guards];
            uint8_t lhs = operand(&t, i);
            t.ops[t.nops++] = (JOp){op, 0, lhs, operand(&t, i)};
        }
        if (i < count) {
            uint8_t op = arithmetic[pick(sizeof arithmetic)];
            uint8_t lhs = operand(&t, i);
            t.ops[t.nops++] = (JOp){op, (uint8_t)(J_TEMP + i), lhs, operand(&t, i)};
        }
    }
    for (unsigned i = 0; i < t.nlocals; ++i) {
        t.local[i] = i;
        if (!i || pick(2)) t.output[i] = (uint8_t)(J_TEMP + pick(count));
    }
    return t;
}

int main(void)
{
    unsigned compiled = 0;
    for (unsigned i = 0; i < 192; ++i) {
        JTrace t = generate(i);
        uint8_t code[J_CODE];
        if (!j_valid(&t) || !j_arm64(&t, code) || !j_x64(&t, code)) {
            fprintf(stderr, "JIT trace %u rejected\n", i);
            return EXIT_FAILURE;
        }
        JNative native = {0};
        bool active = j_native(&native, &t);
        if (active) ++compiled;
        for (unsigned j = 0; j < 24; ++j) {
            int64_t ref[J_SLOTS] = {0}, actual[J_SLOTS];
            for (unsigned k = 0; k < t.nlocals; ++k) ref[k] = sample(j);
            memcpy(ref + J_LOCALS, t.constants, sizeof t.constants);
            memcpy(actual, ref, sizeof ref);
            size_t limit = j < 2 ? j : 2 + pick(31);
            /* Single-step the reference to also test batching if native
             * compilation is disabled on this host. */
            size_t done = 0;
            while (done < limit && j_portable(&t, ref, 1)) ++done;
            size_t result = active ? native.entry(actual, limit) : j_portable(&t, actual, limit);
            if (result != done || memcmp(ref, actual, t.nlocals * sizeof *ref)) {
                fprintf(stderr, "JIT mismatch on trace %u, trial %u\n", i, j);
                if (active) j_release(&native);
                return EXIT_FAILURE;
            }
        }
        if (active) j_release(&native);
    }
    printf("JIT differential checked 192 traces, %u native\n", compiled);
    return EXIT_SUCCESS;
}
