#include "rubynho.h"
#include <assert.h>
#include <string.h>

#define STRINGIFY_INNER(x) #x
#define STRINGIFY(x) STRINGIFY_INNER(x)

int main(void)
{
    const char *version = rn_version();
    assert(!strcmp(version, RN_VERSION));
    assert(!strcmp(version, STRINGIFY(RN_VERSION_MAJOR) "."
                            STRINGIFY(RN_VERSION_MINOR) "."
                            STRINGIFY(RN_VERSION_PATCH)));
    rn_State *L = rn_open();
    assert(L && rn_eval(L, "RUBY_ENGINE_VERSION == '" RN_VERSION "'") == RN_OK);
    assert(rn_toboolean(L, -1));
    rn_close(L);
    assert(!strcmp(version, RN_VERSION));
    return 0;
}
