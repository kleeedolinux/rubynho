#include "rubynho.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool matches(rn_State *L, int index, const char *expected)
{
    size_t length;
    const char *bytes = rn_tolstring(L, index, &length);
    return bytes && length == strlen(expected) && memcmp(bytes, expected, length) == 0;
}

static int collect_and_echo(rn_State *L)
{
    rn_gc(L);
    if (rn_gettop(L) != 1 || !matches(L, 1, "arg") || !rn_pushvalue(L, 1))
        return rn_error(L, "lost native argument during collection");
    return 1;
}

static bool check_roots(rn_State *L)
{
    if (!rn_register(L, "collect_and_echo", collect_and_echo) ||
        !rn_pushstring(L, "host")) return false;

    /* Collect with a live local, a partially evaluated expression and a
       callback argument. All three strings are built at runtime. */
    if (rn_loadstring(L, "local = 'loc' + 'al'; "
                         "('op' + 'erand') + collect_and_echo('a' + 'rg') + local") != RN_OK)
        return false;
    size_t before = rn_stats(L).collections;
    rn_gc(L);
    if (rn_stats(L).collections <= before || rn_pcall(L, 0) != RN_OK ||
        !matches(L, -1, "operandarglocal") || !rn_pop(L, 1)) return false;

    /* After the defining frame returns, only the Proc on the API stack
       keeps its environment, array and nested string reachable. */
    if (rn_eval(L, "def capture; x = ['cap' + 'ture']; "
                   "->(suffix) { x[0] + suffix }; end; capture()") != RN_OK ||
        rn_type(L, -1) != RN_PROC || !rn_pushstring(L, "d")) return false;
    rn_gc(L);
    if (rn_callmethod(L, "call", 1) != RN_OK) return false;
    rn_gc(L);
    return rn_gettop(L) == 2 && matches(L, 1, "host") && matches(L, 2, "captured");
}

int main(void)
{
    rn_State *L = rn_open();
    if (!L) return EXIT_FAILURE;
    bool ok = check_roots(L);
    if (!ok) fprintf(stderr, "VM GC roots failed: %s\n", rn_lasterror(L));
    rn_close(L);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
