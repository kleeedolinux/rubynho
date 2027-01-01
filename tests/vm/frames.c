#include "rubynho.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static void result(rn_State *L, const char *source, int64_t expected)
{
    if (rn_eval(L, source) != RN_OK || rn_gettop(L) != 2 ||
        !rn_isinteger(L, -1) || rn_tointeger(L, -1) != expected) {
        const char *error = rn_lasterror(L);
        fprintf(stderr, "frame test failed for %s\n%s\n", source, error ? error : "");
        exit(EXIT_FAILURE);
    }
    if (!rn_pop(L, 1)) exit(EXIT_FAILURE);
    assert(rn_gettop(L) == 1 && rn_tointeger(L, 1) == 81);
}

int main(void)
{
    rn_State *L = rn_open();
    if (!L || !rn_pushinteger(L, 81)) return EXIT_FAILURE;

    /* Both a live operand and a local survive the recursive call. */
    result(L, "def sum_to(n); if n == 0; return 0; end; "
              "k = n; n + sum_to(n - 1) + k; end; sum_to(12)", 156);

    /* Nested argument evaluation must preserve previously evaluated arguments. */
    result(L, "def digits(a, b, c); 100 * a + 10 * b + c; end; "
              "digits(7, digits(0, 0, 2), digits(0, 0, 5))", 725);

    /* An inner closure updates a variable two scopes up. The outer block
       parameter shadows the caller's variable of the same name. */
    result(L, "x = 9; s = 0; [2, 3].each { |x| "
              "[4, 5].each { |y| s = s + x * y } }; s + x", 54);

    /* Nonlocal block exits target a specific dynamic invocation, even
     * with intervening blocks and rescue handlers. */
    result(L, "def escape; 2.times { 3.times { return 42 } }; 0; end; escape()", 42);
    result(L, "def interruptible; yield 1; 0; rescue; -1; end; "
              "interruptible { |n| break n + 41 }", 42);
    result(L, "def intercept(&b); b.call(7); end; intercept { |n| n * 6 }", 42);
    result(L, "def digits_rest(a, b=2, *middle, z); "
              "100*a + 10*b + z + middle.length; end; "
              "digits_rest(1, 3) + digits_rest(4, 5, 6, 7, 8)", 583);
    result(L, "def mixed(a=1, *rest, x:); a + rest.length + x; end; "
              "mixed(2, 7, 8, x: 38)", 42);
    result(L, "[[6, 7]].map { |x, y| x * y }[0]", 42);
    result(L, "def try_again; i = 0; begin; i += 1; 42 / (i - 1); "
              "rescue ZeroDivisionError; retry; end; end; try_again()", 42);
    result(L, "n = 0; begin; begin; raise 'x'; ensure; n = 1; end; "
              "rescue RuntimeError; n + 41; end", 42);

    result(L, "class Base; def combine(a,b:); yield a+b; end; end; "
              "class Child < Base; def combine(a,b:); super { |y| y+1 }; end; end; "
              "Child.new.combine(1,b:40)", 42);

    result(L, "class Counter; @@n ||= 40; def value; @@n; end; end; "
              "class SubCounter < Counter; @@n += 2; end; Counter.new.value", 42);
    result(L, "class Probe; @@x = nil; def check; "
              "if defined?(@@x) && !defined?(@missing); 42; end; end; end; "
              "Probe.new.check", 42);
    result(L, "def cleanup; begin; [1].each { return 2 }; rescue; return 0; "
              "ensure; $done = 40; end; end; cleanup() + $done", 42);

    /* Unwinding a depth failure must release each frame and its stack slots.
       Repeat in the same state to catch a leaked recursion counter. */
    for (int i = 0; i < 2; ++i) {
        rn_Status status = rn_eval(L, "def recurse(n); recurse(n + 1); end; recurse(0)");
        if (status != RN_LIMIT || rn_gettop(L) != 1) {
            fprintf(stderr, "unexpected recursion status %d, stack depth %d\n",
                    (int)status, rn_gettop(L));
            rn_close(L);
            return EXIT_FAILURE;
        }
        assert(rn_lasterror(L) && *rn_lasterror(L));
        rn_clearerror(L);
        rn_gc(L);
        result(L, "sum_to(6)", 42);
    }
    rn_close(L);
    return EXIT_SUCCESS;
}
