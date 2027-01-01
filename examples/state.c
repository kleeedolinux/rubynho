/* Linker baseline only. This host initializes the library and runs no Ruby. */
#include "rubynho.h"

int main(void)
{
    rn_State *L = rn_open();
    if (!L) return 1;
    rn_close(L);
    return 0;
}
