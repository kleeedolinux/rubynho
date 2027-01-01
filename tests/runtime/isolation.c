#include "rubynho.h"
#include <assert.h>
#include <string.h>

static int nested(rn_State *L)
{
    assert(rn_eval(L, "i = 0; while i < 10000; i += 1; end") == RN_LIMIT);
    rn_clearerror(L);
    assert(rn_status(L) == RN_LIMIT);
    return 0;
}

static void reenter(void *context, const char *bytes, size_t len)
{
    rn_State *L = *(rn_State **)context;
    assert(bytes && len);
    rn_gc(L);
    assert(rn_eval(L, "42") == RN_API);
}

int main(void)
{
    rn_Config c = rn_default_config();
    assert(c.memory_limit && c.output_limit && c.call_limit && c.instruction_limit);
    assert(!c.native_jit && !c.write);
    rn_State *a = rn_open();
    assert(a && rn_register(a, "nested", nested));
    assert(rn_eval(a, "$x = 42") == RN_OK);
    c.instruction_limit = 1;
    rn_State *b = rn_newstate(&c);
    assert(b && !rn_stats(b).instructions);
    assert(rn_eval(b, "42") == RN_LIMIT);
    rn_close(b);
    c.instruction_limit = 10000;
    c.write = reenter;
    c.write_data = &b;
    b = rn_newstate(&c);
    assert(b);
    assert(rn_eval(b, "$x") == RN_OK && rn_isnil(b, -1));
    assert(rn_eval(b, "nested()") != RN_OK);
    assert(rn_eval(b, "puts 'hi'") == RN_API);
    rn_clearerror(b);
    assert(rn_register(b, "nested", nested));
    uint64_t before = rn_stats(b).instructions;
    assert(rn_eval(b, "begin; nested(); rescue; 7; end") == RN_LIMIT);
    assert(rn_stats(b).instructions - before == c.instruction_limit);
    rn_interrupt(b, true);
    assert(rn_eval(b, "1 + 1") == RN_LIMIT);
    assert(strstr(rn_lasterror(b), "interrupt"));
    rn_interrupt(b, false);
    assert(rn_eval(b, "6 * 7") == RN_OK && rn_tointeger(b, -1) == 42);
    assert(rn_eval(a, "$x") == RN_OK && rn_tointeger(a, -1) == 42);
    rn_close(b);
    rn_close(a);
    return 0;
}
