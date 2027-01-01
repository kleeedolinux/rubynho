#include "rubynho.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

/* Ruby passes one argument at index 1. Return the number of results pushed. */
static int twice(rn_State *L)
{
    if (rn_gettop(L) != 1) return rn_error(L, "twice expects one integer");
    int64_t n;
    if (!rn_checkinteger(L, 1, &n)) return -1;
    if (n < INT64_MIN / 2 || n > INT64_MAX / 2)
        return rn_error(L, "twice result exceeds int64 range");
    if (!rn_pushinteger(L, n * 2))
        return rn_error(L, "cannot push result");
    return 1;
}

int main(void)
{
    rn_State *L = rn_open();
    if (!L) {
        fputs("Could not create Rubynho state\n", stderr);
        return EXIT_FAILURE;
    }

    int status = EXIT_FAILURE;
    if (!rn_register(L, "twice", twice) ||
        rn_loadstring(L, "twice(20 + 1)") != RN_OK ||
        rn_pcall(L, 0) != RN_OK) {
        fprintf(stderr, "%s\n", rn_lasterror(L));
    } else if (!rn_isinteger(L, -1)) {
        fputs("Expected an integer result\n", stderr);
    } else {
        /* The protected call replaced the script with its result. */
        printf("%" PRId64 "\n", rn_tointeger(L, -1));
        status = EXIT_SUCCESS;
    }

    rn_close(L);
    return status;
}
