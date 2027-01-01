#include "rubynho.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "sites.c:%d: %s (%s)\n", __LINE__, #condition, rn_lasterror(L)); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static int counter(rn_State *L)
{
    int *calls = rn_userdata(L);
    return rn_pushinteger(L, ++*calls) ? 1 : -1;
}

typedef struct {
    size_t len;
    unsigned char bytes[1024];
} Image;

static bool collect_image(void *data, const void *bytes, size_t len)
{
    Image *image = data;
    if (len > sizeof image->bytes - image->len) return false;
    memcpy(image->bytes + image->len, bytes, len);
    image->len += len;
    return true;
}

/* Keep the loaded function rooted and invoke precisely the same bytecode.
 * Check deltas since the counters also include earlier eval calls. */
static uint64_t run(rn_State *L, int64_t expected, uint64_t hits, uint64_t misses)
{
    rn_Stats before = rn_stats(L);
    CHECK(rn_pushvalue(L, -1));
    CHECK(rn_pcall(L, 0) == RN_OK);
    rn_Stats after = rn_stats(L);
    CHECK(rn_isinteger(L, -1) && rn_tointeger(L, -1) == expected);
    CHECK(after.cache_hits - before.cache_hits == hits);
    CHECK(after.cache_misses - before.cache_misses == misses);
    CHECK(rn_pop(L, 1));
    return after.instructions - before.instructions;
}

int main(void)
{
    int calls = 0;
    rn_Config config = rn_default_config();
    config.userdata = &calls;
    config.jit = false;
    rn_State *L = rn_newstate(&config);
    CHECK(L && rn_register(L, "site_counter", counter));
    CHECK(rn_eval(L, "def site_echo(x); x; end") == RN_OK && rn_pop(L, 1));

    /* Two instructions using the same name start cold independently. */
    CHECK(rn_loadstring(L, "site_echo(40) + site_echo(2)") == RN_OK);
    Image initial = {0}, warm = {0};
    CHECK(rn_dump(L, -1, collect_image, &initial));
    uint64_t cold = run(L, 42, 0, 2);
    CHECK(run(L, 42, 2, 0) == cold);
    CHECK(rn_dump(L, -1, collect_image, &warm));
    CHECK(initial.len == warm.len && !memcmp(initial.bytes, warm.bytes, initial.len));
    rn_gc(L);
    CHECK(run(L, 42, 0, 2) == cold);
    CHECK(rn_loadbytecode(L, warm.bytes, warm.len) == RN_OK);
    CHECK(run(L, 42, 0, 2) == cold);
    CHECK(run(L, 42, 2, 0) == cold);
    CHECK(rn_pop(L, 1));
    CHECK(rn_eval(L, "def site_echo(x); x + 1; end") == RN_OK && rn_pop(L, 1));
    run(L, 44, 0, 2);
    run(L, 44, 2, 0);
    CHECK(rn_pop(L, 1));

    /* Alternate classes at one instruction. A name-only cache thrashes. */
    CHECK(rn_loadstring(L,
        "class First; def amount; 1; end; end;"
        "class Second; def amount; 2; end; end;"
        "a = First.new; b = Second.new; i = 0; total = 0;"
        "while i < 20; obj = i % 2 == 0 ? a : b; total += obj.amount; i += 1; end;"
        "total") == RN_OK);
    run(L, 30, 18, 2);
    CHECK(rn_pop(L, 1));

    /* A third class at the same bytecode offset must spill into the
     * next pair without displacing either of the first two classes. */
    CHECK(rn_loadstring(L,
        "class Third; def amount; 3; end; end;"
        "a=First.new; b=Second.new; c=Third.new; i=0; total=0;"
        "while i<30; total+=a.amount; t=a; a=b; b=c; c=t; i+=1; end; total") == RN_OK);
    rn_gc(L);
    run(L, 60, 27, 3);
    CHECK(rn_pop(L, 1));

    /* Neither native callbacks nor metered name lookups can be promoted. */
    CHECK(rn_loadstring(L, "site_counter()") == RN_OK);
    run(L, 1, 0, 1);
    run(L, 2, 0, 1);
    CHECK(rn_pop(L, 1));

#define LONG_NAME "a_long_method_name_that_must_charge_for_every_single_lookup_in_the_loop"
    CHECK(rn_eval(L, "def " LONG_NAME "(x); x + 1; end") == RN_OK && rn_pop(L, 1));
    CHECK(rn_loadstring(L, LONG_NAME "(40) + " LONG_NAME "(2)") == RN_OK);
    uint64_t metered = run(L, 44, 0, 2);
    CHECK(run(L, 44, 0, 2) == metered);
    CHECK(rn_pop(L, 1));
    CHECK(rn_loadstring(L, "site_echo(40) + site_echo(2)") == RN_OK);
    CHECK(run(L, 44, 0, 2) + 2 == metered);
    CHECK(rn_pop(L, 1));

    /* Deep inherited lookups also carry a per-call work charge. */
    CHECK(rn_loadstring(L,
        "class A0; def amount; 1; end; end;"
        "class A1 < A0; end; class A2 < A1; end; class A3 < A2; end;"
        "class A4 < A3; end; class A5 < A4; end; class A6 < A5; end;"
        "class A7 < A6; end; a = A7.new; total = 0;"
        "while total < 8; total += a.amount; end; total") == RN_OK);
    run(L, 8, 0, 8);
    rn_close(L);

    /* Primitive sends must retain Ruby and native dispatch precedence
     * after warming the negative name cache. */
    calls = 0;
    L = rn_newstate(&config);
    CHECK(L && rn_loadstring(L, "'hello'.length") == RN_OK);
    uint64_t normal = run(L, 5, 0, 0);
    CHECK(run(L, 5, 0, 0) == normal);
    CHECK(rn_register(L, "length", counter));
    run(L, 1, 0, 0);
    run(L, 2, 0, 0);
    CHECK(rn_eval(L, "class String; def length = 42; end") == RN_OK && rn_pop(L, 1));
    run(L, 42, 0, 0);
    CHECK(calls == 2);
    rn_close(L);

    L = rn_newstate(&config);
    CHECK(L && rn_loadstring(L, "[1, 2].size") == RN_OK);
    run(L, 2, 0, 0);
    run(L, 2, 0, 0);
    CHECK(rn_eval(L, "class Array; def size = 17; end") == RN_OK && rn_pop(L, 1));
    run(L, 17, 0, 0);
    CHECK(rn_pop(L, 1));
    CHECK(rn_loadstring(L, "(-123).to_s.length + 'é'.length + 'Ab'.upcase.downcase.bytesize") == RN_OK);
    normal = run(L, 7, 0, 0);
    CHECK(run(L, 7, 0, 0) == normal);
    rn_close(L);
    return EXIT_SUCCESS;
}
