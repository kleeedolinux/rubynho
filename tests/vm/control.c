#include "rubynho.h"

#include <assert.h>
#include <stdio.h>

static const struct {
    const char *source;
    int64_t result;
} cases[] = {
    {"2 + 3 * 4 - 5", 9},
    {"2 ** 3 ** 2", 512},
    {"-2 ** 2 + (-2) ** 2", 0},
    {"if 0; 7; else; 1 / 0; end", 7},
    {"if nil; 1 / 0; elsif false; 1 / 0; else; 3; end", 3},
    {"(if false; 42; end) || 9", 9},
    {"false && (1 / 0) || 8", 8},
    {"0 || (1 / 0)", 0},
    {"x = 1; nil && (x = 7); true || (x = 8); x", 1},
    {"x = 1; true && (x = 7); false || (x = x + 2); x", 9},
    {"1 + while true; x = [0, if true; break 42; end]; end", 43},
    {"i = 0; while i < 5000; i += 1; [0, if true; next; end]; end; i", 5000},
    {"x = 9223372036854775807; y = x + 1; y - 9223372036854775766", 42},
    {"while false; 1 / 0; end; 42", 42},
    {"i = 0; s = 0; while i < 3000; s = s + i; i = i + 1; end; s", 4498500},
    {"i = 0; s = 0; while i < 10; i = i + 1; if i % 2 == 0; s = s + i; end; end; s", 30},
    {"i = 3; s = 0; while i > 0; j = i; while j > 0; s = s + j; j = j - 1; end; i = i - 1; end; s", 10}
};

static int run(bool jit)
{
    rn_State *L = rn_open();
    if (!L) return 1;
    rn_setjit(L, jit);
    /* Keep an unrelated host value below every expression's result. */
    bool ok = rn_pushinteger(L, -123);
    for (size_t i = 0; ok && i < sizeof cases / sizeof cases[0]; ++i) {
        ok = rn_eval(L, cases[i].source) == RN_OK && rn_gettop(L) == 2 &&
             rn_type(L, -1) == RN_INTEGER && rn_tointeger(L, -1) == cases[i].result &&
             rn_pop(L, 1) && rn_tointeger(L, 1) == -123;
        if (!ok) {
            fprintf(stderr, "VM control failed (jit=%d) on %s\n", jit, cases[i].source);
            if (rn_status(L) != RN_OK) fprintf(stderr, "%s\n", rn_lasterror(L));
        }
    }
    rn_close(L);
    assert(ok);
    return ok ? 0 : 1;
}

int main(void)
{
    return run(false) || run(true);
}
