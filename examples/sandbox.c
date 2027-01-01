#include "rubynho.h"
#include <inttypes.h>
#include <stdio.h>

int main(void)
{
    rn_Config config = rn_default_config();
    config.memory_limit = 128 * 1024;
    config.instruction_limit = 10000;
    config.call_limit = 16;
    config.output_limit = 256;
    rn_State *L = rn_newstate(&config);
    if (!L) return 1;

    /* A rescue clause cannot reset a host resource limit. */
    rn_Status status = rn_eval(L, "begin; while true; end; rescue; 1; end");
    if (status != RN_LIMIT) {
        fprintf(stderr, "unexpected status %d\n", (int)status);
        rn_close(L);
        return 1;
    }
    printf("stopped after %" PRIu64 " work units: %s\n",
           rn_stats(L).instructions, rn_lasterror(L));

    /* Compile once. A protected call consumes its copy of the callable. */
    if (rn_loadstring(L, "$points * 2") != RN_OK) goto error;
    for (int i = 20; i <= 22; ++i) {
        if (!rn_pushinteger(L, i) || !rn_setglobal(L, "points") ||
            !rn_pushvalue(L, 1) || rn_pcall(L, 0) != RN_OK ||
            !rn_isinteger(L, -1)) goto error;
        printf("%d -> %" PRId64 "\n", i, rn_tointeger(L, -1));
        if (!rn_pop(L, 1)) goto error;
    }
    rn_close(L);
    return 0;
error:
    fprintf(stderr, "sandbox example failed: %s\n", rn_lasterror(L));
    rn_close(L);
    return 1;
}
