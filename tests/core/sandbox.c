#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char bytes[4];
    size_t used;
} Output;

static void capture(void *data, const char *bytes, size_t length)
{
    Output *out = data;
    assert(length <= sizeof out->bytes - out->used);
    memcpy(out->bytes + out->used, bytes, length);
    out->used += length;
}

static void rejected(rn_State *L, const char *source, rn_Status reason)
{
    rn_Status result = rn_eval(L, source);
    if (result != reason)
        fprintf(stderr, "%s returned %d, expected %d (%s)\n",
                source, (int)result, (int)reason, rn_lasterror(L));
    assert(result == reason);
    assert(rn_status(L) == reason && rn_lasterror(L)[0]);
    assert(rn_gettop(L) == 1);
    rn_clearerror(L);
    size_t collections = rn_stats(L).collections;
    rn_gc(L);
    assert(rn_stats(L).collections == collections + 1);
    assert(rn_isstring(L, 1) && strcmp(rn_tostring(L, 1), "root") == 0);
}

int main(void)
{
    Output out = {0};
    rn_Config config = rn_default_config();
    config.write = capture;
    config.write_data = &out;
    config.output_limit = sizeof out.bytes;
    config.instruction_limit = 1024;
    rn_State *L = rn_newstate(&config);
    assert(L && rn_pushstring(L, "root"));

    /* Probe names without passing a path, command or external resource. */
    const char *absent[] = {
        "File", "IO", "Process", "ENV", "system()", "exec()", "open()",
        "require()", "load()", "eval('42')", "Kernel.eval('42')"
    };
    for (size_t i = 0; i < sizeof absent / sizeof absent[0]; ++i)
        rejected(L, absent[i], RN_NAME);

    rejected(L, "begin; 10000.times { 1 }; rescue; 42; end", RN_LIMIT);
    /* Shared empty arrays cost little to build but have 4096 paths.
     * Traversing them in native puts must consume fuel even with no bytes. */
    rejected(L, "a = []; 12.times { a = [a, a] }; puts(a)", RN_LIMIT);
    assert(out.used == 0);

    rejected(L, "begin; print('ab'); print('cd'); print('e'); rescue; 42; end",
             RN_LIMIT);
    assert(out.used == 4 && !memcmp(out.bytes, "abcd", 4));
    out.used = 0;
    assert(rn_eval(L, "puts('abc'); 6 * 7") == RN_OK);
    assert(out.used == 4 && !memcmp(out.bytes, "abc\n", 4));
    assert(rn_gettop(L) == 2 && rn_tointeger(L, -1) == 42);
    rn_close(L);

    /* Isolate memory exhaustion from the cost of filling a sparse array. */
    config.memory_limit = 1024 * 1024;
    config.instruction_limit = 1000000;
    L = rn_newstate(&config);
    assert(L && rn_pushstring(L, "root"));
    rejected(L, "begin; a = []; a[200000] = 1; rescue; 42; end", RN_MEMORY);
    assert(rn_stats(L).peak_memory <= config.memory_limit);
    assert(rn_eval(L, "40 + 2") == RN_OK && rn_tointeger(L, -1) == 42);
    rn_close(L);
    return 0;
}
