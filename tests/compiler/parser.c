#include "rubynho.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do {                                               \
    if (!(test)) {                                                      \
        const char *error = L ? rn_lasterror(L) : NULL;                 \
        fprintf(stderr, "%s:%d: %s failed for %.100s (%s)\n",           \
                __FILE__, __LINE__, #test, source, error ? error : ""); \
        exit(EXIT_FAILURE);                                             \
    }                                                                   \
} while (0)

static void result(rn_State *L, const char *source, int64_t expected)
{
    CHECK(rn_eval(L, source) == RN_OK);
    CHECK(rn_gettop(L) == 2);
    CHECK(rn_isinteger(L, -1) && rn_tointeger(L, -1) == expected);
    CHECK(rn_pop(L, 1));
}

static void reject(rn_State *L, const char *source, bool deep)
{
    rn_Status status = rn_loadbuffer(L, source, strlen(source), "parser.rb");
    CHECK(status == RN_SYNTAX || (deep && status == RN_LIMIT));
    CHECK(rn_status(L) == status);
    CHECK(rn_lasterror(L) && *rn_lasterror(L));
    CHECK(rn_gettop(L) == 1 && rn_tointeger(L, 1) == 1234);
    rn_clearerror(L);
    result(L, "6 * 7", 42);
}

int main(void)
{
    const char *source = "<state>";
    rn_State *L = rn_open();
    CHECK(L && rn_pushinteger(L, 1234));

    /* The source span needn't include a trailing NUL. Execution happens later. */
    char bytes[] = {'"', 'a', '"'};
    CHECK(rn_loadbuffer(L, bytes, sizeof bytes, "span.rb") == RN_OK);
    memset(bytes, '!', sizeof bytes);
    rn_gc(L);
    CHECK(rn_pcall(L, 0) == RN_OK);
    size_t len;
    const char *value = rn_tolstring(L, -1, &len);
    CHECK(rn_gettop(L) == 2 && value && len == 1 && value[0] == 'a');
    CHECK(rn_pop(L, 1));

    result(L, "2 + 3 * 4 ** 2", 50);
    result(L, "-2 ** 2 + 2 ** 3 ** 2", 508);
    result(L, "-3.abs", 3);
    result(L, "- 3.abs", -3);
    result(L, "[2].map { it; [3].map { it } }[0][0]", 3);
    result(L, "[2].map { |it| [3].map { it } }[0][0]", 2);
    result(L, "[2].map { it=7; _1 }[0]", 2);
    result(L, "a,b=1,2; a,b=b,a; a*10+b", 21);
    result(L, "a=[1]; a[0]+=2; a[0] ||= 4; a[0]", 3);
    result(L, "x = 1; defined?(x = 42); x", 1);
    result(L, "@x = nil; defined?(@x) ? 1 : 0", 1);
    result(L, "defined?(MissingName) ? 1 : 0", 0);
    result(L, "class Counter; @@n ||= 0; def take; @@n += 1; end; end; "
              "class Child < Counter; end; Child.new.take; Counter.new.take", 2);
    result(L, "x = 1; false && (x = 9); true || (x = 7); x", 1);
    result(L, "false ? 1 : true ? 2 : 3", 2);
    result(L, "x = 1; x +=\n 2 * 3; x", 7);
    result(L, "if false; 100; elsif 0; 200; else; 300; end", 200);
    result(L, "x = 0; while x < 3; x += 1; end; x", 3);
    result(L, "1 + while true; x = [0, if true; break 42; end]; end", 43);
    result(L, "def twice(x); x * 2; end; twice 3 + 4", 14);
    result(L, "{a: [7, 9]}[:a][1]", 9);
    result(L, "n = 1; [2, 3].each { |x| n *= x }; n", 6);

    reject(L, "1\n2 + )", false);
    reject(L, "def f(x, x); x; end", false);
    reject(L, "[1].map { _1; [2].map { _1 } }", false);
    reject(L, "[1].map { [2].map { _1 }; _1 }", false);
    reject(L, "[1].map { |x| it }", false);
    reject(L, "if true\n1", false);
    reject(L, "[1, 2}", false);
    reject(L, "1 2", false);
    reject(L, "\"unterminated", false);

    /* Both inputs are valid Ruby except for implementation depth limits. */
    enum { DEPTH = 2048 };
    char nested[2 * DEPTH + 2];
    memset(nested, '(', DEPTH);
    nested[DEPTH] = '1';
    memset(nested + DEPTH + 1, ')', DEPTH);
    nested[2 * DEPTH + 1] = '\0';
    reject(L, nested, true);
    memset(nested, '!', DEPTH);
    nested[DEPTH + 1] = '\0';
    reject(L, nested, true);

    rn_close(L);
    return 0;
}
