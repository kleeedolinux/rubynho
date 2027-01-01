/* A complete in-process host. No CLI, I/O, native callbacks or bytecode files. */
#include "rubynho.h"

int main(void)
{
    rn_State *L = rn_open();
    if (!L) return 1;
    bool ok = rn_eval(L, "6 * 7") == RN_OK && rn_isinteger(L, -1) &&
              rn_tointeger(L, -1) == 42;
    rn_close(L);
    return ok ? 0 : 1;
}
