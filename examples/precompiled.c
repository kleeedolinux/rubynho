/* The build generates the bytes from trusted Ruby source. The deployed
 * executable needs neither the source compiler nor external input files. */
#include "rubynho.h"

static const unsigned char program[] = {
#include "program.inc"
};

int main(void)
{
    rn_State *L = rn_open();
    if (!L) return 1;
    bool ok = rn_loadbytecode(L, program, sizeof program) == RN_OK &&
              rn_pcall(L, 0) == RN_OK && rn_isinteger(L, -1) &&
              rn_tointeger(L, -1) == 42;
    rn_close(L);
    return ok ? 0 : 1;
}
