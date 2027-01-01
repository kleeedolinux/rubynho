#include "rubynho.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(test) do { \
    if (!(test)) { \
        fprintf(stderr, "JIT loop check failed at line %d: %s (%s)\n%s\n", \
                __LINE__, #test, rn_lasterror(L), source); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static void check_loop(const char *source, int64_t expected, bool native)
{
    rn_Config config = rn_default_config();
    config.native_jit = native;
    rn_State *L = rn_newstate(&config);
    CHECK(L);
    size_t baseline = rn_stats(L).memory_used;
    CHECK(rn_loadstring(L, source) == RN_OK);

    /* Reuse the same compiled function across toggles and collections. */
    for (int pass = 0; pass < 3; ++pass) {
        bool enabled = pass != 1;
        rn_setjit(L, enabled);
        rn_Stats before = rn_stats(L);
        CHECK(rn_pushvalue(L, 1) && rn_pcall(L, 0) == RN_OK);
        CHECK(rn_gettop(L) == 2 && rn_isinteger(L, -1));
        CHECK(rn_tointeger(L, -1) == expected);
        rn_Stats after = rn_stats(L);
        CHECK((after.jit_entries > before.jit_entries) == enabled);
        CHECK((after.jit_exits > before.jit_exits) == enabled);
        CHECK((after.jit_compiles > before.jit_compiles) == (pass == 0));
        if (!native || !enabled)
            CHECK(after.jit_native_entries == before.jit_native_entries);
        CHECK(rn_pop(L, 1));
        rn_gc(L);
    }
    CHECK(rn_pop(L, 1));
    rn_gc(L);
    CHECK(rn_stats(L).memory_used == baseline);
    rn_close(L);
}

int main(void)
{
    for (int native = 0; native <= 1; ++native) {
        check_loop("i = 1; s = 0; while i <= 4; j = 1; while j <= 128; "
                   "s += i * j; j += 1; end; i += 1; end; s", 82560, native != 0);
        check_loop("i = 513; s = 0; until i <= 0; s += i; i -= 2; end; s",
                   66049, native != 0);
        /* More than one batch, with a dynamic bound and stride. */
        check_loop("i = 0; sum = 0; stride = 2; bound = 140000; "
                   "while i < bound; sum += i; i += stride; end; sum",
                   INT64_C(4899930000), native != 0);
        /* Do not hoist a bound which is also the accumulator. */
        check_loop("i = -200; bound = 10000; "
                   "while i < bound; bound += i; i += 1; end; i",
                   -140, native != 0);
        check_loop("i = -512; s = 0; while i < 512; "
                   "s += ((~i ^ -i) | (i & 3)) % 16; i += 1; end; s",
                   4608, native != 0);
        /* The two paths write disjoint locals. Include negative dividends. */
        check_loop("i = -250; x = 0; y = 0; while i < 240; if i % 7 < 3; "
                   "x += i; else; y += i * 2; end; i += 1; end; x * 10000 + y",
                   -10153360, native != 0);
        check_loop("i = -600; s = 0; while i < 800; if i % 11 == 7; "
                   "s += i; end; i += 1; end; s", 12864, native != 0);
        /* An equivalent negative index observes the staged write. */
        check_loop("a=[3,5]; i=0; s=0; while i<300; a[i%2]=i; "
                   "s+=a[i%2-2]; i+=1; end; s", 44850, native != 0);
        /* Replay a failed store on the growth path, including its nil gap. */
        check_loop("a=[0]; i=0; while i<300; a[i & 64]=i; i+=1; end; a[64]",
                   255, native != 0);
        /* The failing guard still increments i, exactly once. */
        check_loop("i = 0; s = 0; while (i += 1) < 256; s += i; end; "
                   "i * 100000 + s", 25632640, native != 0);
    }
    return EXIT_SUCCESS;
}
