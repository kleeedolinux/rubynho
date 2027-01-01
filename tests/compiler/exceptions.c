#include "rubynho.h"
#include <stdio.h>
#include <stdlib.h>

static void check(rn_State *L, const char *source, int64_t expected)
{
    if (rn_eval(L, source) != RN_OK || rn_gettop(L) != 1 ||
        !rn_isinteger(L, -1) || rn_tointeger(L, -1) != expected || !rn_pop(L, 1)) {
        const char *error = rn_lasterror(L);
        fprintf(stderr, "unexpected result for %s (%s)\n", source, error ? error : "");
        exit(EXIT_FAILURE);
    }
}

int main(void)
{
    rn_State *L = rn_open();
    if (!L) return EXIT_FAILURE;

    check(L, "x = 1/0 rescue ($!.class == ZeroDivisionError ? 7 : 9); x", 7);
    check(L, "begin; begin; raise Exception; rescue; 1; end; rescue Exception; 2; end", 2);
    check(L, "begin; begin; raise 'x'; rescue 1; 1; end; rescue TypeError; 2; end", 2);
    check(L, "begin; begin; raise 'abc'; rescue => e; e = nil; raise; end; "
             "rescue TypeError, RuntimeError => e; e.message.length; end", 3);
    check(L, "i = 0; begin; i += 1; raise if i < 3; rescue; retry; "
             "else; i += 4; ensure; i *= 2; end; i", 14);

    /* Run ensure exactly once across loop exits and across Ruby frames. */
    check(L, "i = 0; n = 0; while true; begin; i += 1; redo if i == 1; "
             "next if i == 2; break; ensure; n += i; end; end; n", 6);
    check(L, "1 + (while true; begin; 4; ensure; break 2; end; end)", 3);
    check(L, "def f; [1].each { return 7 }; rescue; 0; ensure; $seen = 4; end; "
             "f + $seen", 11);
    check(L, "def g; yield; ensure; $seen = 2; end; g { break 5 } + $seen", 7);
    check(L, "def h; begin; return 3; ensure; return 8; end; end; h", 8);

    if (rn_loadstring(L, "begin; rescue; begin; 1; ensure; retry; end; end") != RN_SYNTAX)
        return EXIT_FAILURE;
    rn_close(L);
    return 0;
}
