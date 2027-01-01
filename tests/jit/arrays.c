#include "internal.h"
#include "jit/trace.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(test) do { \
    if (!(test)) { \
        fprintf(stderr, "JIT array check failed at line %d: %s\n", __LINE__, #test); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static int override(rn_State *L)
{
    CHECK(rn_pushinteger(L, 9));
    return 1;
}

static void redefinition(bool setter, bool host)
{
    const char *define = setter ?
        "def test(a); i=0; while i<128; a[0]=i; i+=1; end; a[0]; end" :
        "def test(a); i=0; s=0; while i<128; s+=a[0]; i+=1; end; s; end";
    rn_State *L = rn_open();
    CHECK(L && rn_eval(L, define) == RN_OK);
    CHECK(rn_eval(L, "test([2])") == RN_OK);
    CHECK(rn_tointeger(L, -1) == (setter ? 127 : 256));
    uint64_t entries = rn_stats(L).jit_entries;
    CHECK(entries);
    if (host) CHECK(rn_register(L, setter ? "[]=" : "[]", override));
    else CHECK(rn_eval(L, setter ? "class Array; def []=(i,v); 9; end; end"
                                 : "class Array; def [](i); 9; end; end") == RN_OK);
    CHECK(rn_eval(L, "test([2])") == RN_OK);
    CHECK(rn_tointeger(L, -1) == (setter ? 2 : 1152));
    CHECK(rn_stats(L).jit_entries == entries);
    rn_close(L);
}

/* Read back the host-visible array after budget exhaustion, including
 * cutoffs just before and just after the assignment in a partial lap. */
static int64_t cutoff(bool jit, uint64_t budget)
{
    rn_Config config = rn_default_config();
    config.jit = jit;
    config.instruction_limit = budget;
    rn_State *L = rn_newstate(&config);
    CHECK(L && rn_newarray(L) && rn_pushinteger(L, 0) && rn_seti(L, 1, 0));
    CHECK(rn_pushvalue(L, 1) && rn_setglobal(L, "a"));
    CHECK(rn_eval(L, "a=$a; i=0; while i<1000; a[0]+=1; i+=1; end") == RN_LIMIT);
    CHECK((rn_stats(L).jit_entries > 0) == jit);
    rn_clearerror(L);
    CHECK(rn_geti(L, 1, 0) && rn_isinteger(L, -1));
    int64_t result = rn_tointeger(L, -1);
    rn_close(L);
    return result;
}

static void interrupt_before_store(void)
{
    rn_State *L = rn_open();
    CHECK(L);
    Array *array = rn_array(L, 1);
    CHECK(array && rn_array_push(L, array, rn_int(7)));
    JTrace trace = {
        .nlocals = 2, .local = {0, 1}, .nconstants = 1,
        .nops = 2, .array = 2, .cost = 10,
        .ops = {{OP_LT, 0, 0, J_LOCALS}, {J_STORE, 0, 0, J_LOCALS}}
    };
    int64_t slots[J_SLOTS] = {0};
    slots[J_LOCALS] = 1;
    CHECK(j_valid(&trace));
    uint8_t code[J_CODE];
    CHECK(!j_x64(&trace, code) && !j_arm64(&trace, code));
    rn_interrupt(L, true);
    CHECK(!j_array(&trace, slots, 1, L, array));
    CHECK(rn_status(L) == RN_LIMIT && array->items[0].as.i == 7);
    rn_close(L);
}

int main(void)
{
    for (int setter = 0; setter < 2; ++setter) {
        redefinition(setter != 0, false);
        redefinition(setter != 0, true);
    }
    for (uint64_t n = 1500; n < 1540; ++n)
        CHECK(cutoff(false, n) == cutoff(true, n));
    interrupt_before_store();
    return EXIT_SUCCESS;
}
