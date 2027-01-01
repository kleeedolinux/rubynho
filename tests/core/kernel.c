#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char bytes[128];
    size_t len;
} Capture;

static void capture(void *data, const char *bytes, size_t len)
{
    Capture *c = data;
    assert(len <= sizeof c->bytes - c->len);
    if (len) memcpy(c->bytes + c->len, bytes, len);
    c->len += len;
}

static void evaluate(rn_State *L, const char *code)
{
    rn_Status status = rn_eval(L, code);
    if (status != RN_OK) fprintf(stderr, "%s\n%s\n", code, rn_lasterror(L));
    assert(status == RN_OK && rn_gettop(L) == 1);
    rn_gc(L);
}

int main(void)
{
    Capture c = {0};
    rn_Config config = rn_default_config();
    config.write = capture;
    config.write_data = &c;
    rn_State *L = rn_newstate(&config);
    assert(L);

    evaluate(L, "print(\"a\\0b\"); row = [1, nil, \"ok\\n\"]; puts([row, [], row]); p('end')");
    const char expected[] = "a\0b1\n\nok\n1\n\nok\n\"end\"\n";
    assert(c.len == sizeof expected - 1 && !memcmp(c.bytes, expected, c.len));
    assert(rn_isstring(L, -1) && !strcmp(rn_tostring(L, -1), "end"));
    assert(rn_pop(L, 1));

    c.len = 0;
    evaluate(L, "a = []; a.push(a); puts(a)");
    assert(c.len == 6 && !memcmp(c.bytes, "[...]\n", 6));
    assert(rn_isnil(L, -1) && rn_pop(L, 1));

    evaluate(L, "def given; block_given?; end; !given() && given() { 1 }");
    assert(rn_type(L, -1) == RN_BOOL && rn_toboolean(L, -1));
    assert(rn_pop(L, 1));

    /* Tiny inputs distinguish log1p and expm1 from naive subtraction. */
    evaluate(L, "Math.expm1(Math.log1p(1.0e-20))");
    assert(rn_type(L, -1) == RN_FLOAT && fabs(rn_tonumber(L, -1) - 1e-20) < 1e-34);
    assert(rn_pop(L, 1));

    evaluate(L, "Array(nil).length + Array(Integer('42'))[0]");
    assert(rn_isinteger(L, -1) && rn_tointeger(L, -1) == 42);
    assert(rn_pop(L, 1));
    assert(rn_eval(L, "Integer('42x')") == RN_ARGUMENT && rn_gettop(L) == 0);
    evaluate(L, "begin; raise 'missing'; rescue => err; err.message; end");
    assert(rn_isstring(L, -1) && !strcmp(rn_tostring(L, -1), "missing"));
    rn_close(L);
    return 0;
}
