#include "rubynho.h"

#include <stdio.h>
#include <stdlib.h>

/* Exercise optimized calls using repeated executions of the same send site.
 * Timing measurements live in bench/ and do not gate correctness tests. */
static void expect(rn_State *L, const char *code, int64_t answer)
{
    if (rn_eval(L, code) != RN_OK || rn_gettop(L) != 2 ||
        !rn_isinteger(L, -1) || rn_tointeger(L, -1) != answer ||
        !rn_pop(L, 1) || rn_tointeger(L, 1) != 77) {
        fprintf(stderr, "cached call failed: %s\n%s\n", code, rn_lasterror(L));
        exit(EXIT_FAILURE);
    }
}

static int collect(rn_State *L)
{
    rn_gc(L);
    return 0;
}

int main(void)
{
    rn_Config config = rn_default_config();
    config.call_limit = 24;
    rn_State *L = rn_newstate(&config);
    if (!L || !rn_pushinteger(L, 77) || !rn_register(L, "sweep", collect))
        return EXIT_FAILURE;

    expect(L, "def seq(n); if n < 2; n; else; seq(n-1) + seq(n-2); end; end;"
              "seq(12)", 144);

    /* Reopening a superclass invalidates its inherited method. A singleton
     * method must take priority even with an entry for the same class. */
    expect(L, "class Parent; def step(x); x + 1; end; end;"
              "class Child < Parent; end; def apply(obj); obj.step(2); end;"
              "a = Child.new; apply(a); apply(a);"
              "class Parent; def step(x); x + 8; end; end;"
              "n = apply(a); def a.step(x); x + 30; end; n + apply(a)", 42);

    /* An existing field can move when another assignment grows the table. */
    expect(L, "class Box; def add(x); @v ||= 0; @v += x; end;"
              "def grow; @a=1; @b=2; @c=3; @d=4; @e=5; @f=6; @g=7; @h=8; end; end;"
              "box = Box.new; box.add(3); box.add(4); box.grow; box.add(35)", 42);

    expect(L, "def read_pair(x,y); sweep if y; x[0]; end;"
              "i=0; while i<4; item = read_pair([42], i==3); i += 1; end; item", 42);
    expect(L, "def offset(x, by: 1); x+by; end; def bump(x); offset(x); end;"
              "bump(0); bump(1); bump(39) + offset(0,by:2)", 42);

    if (rn_eval(L, "def dive(x); dive(x); end; dive(0)") != RN_LIMIT ||
        rn_gettop(L) != 1) return EXIT_FAILURE;
    rn_clearerror(L);
    expect(L, "seq(8)", 21);
    /* Warm builtin indexing in the interpreter. Check growth and negative
     * indexes, then ensure a class edit invalidates both cached misses. */
    rn_setjit(L, false);
    expect(L, "def at(a,i); a[i]; end; def put(a,i,v); a[i]=v; end;"
              "a=[0]; at(a,0); put(a,0,11); put(a,3,31);"
              "at(a,-1) + at(a,0)", 42);
    expect(L, "class Array; def [](i); 40; end; def []=(i,v); 0; end; end;"
              "a=[1]; put(a,0,2) + at(a,0)", 42);
    rn_close(L);
    return EXIT_SUCCESS;
}
