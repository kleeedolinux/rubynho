/* Exercise source lengths and failed growth at different stages of
 * compilation and execution. Run with sanitizers and a fixed seed in CI. */
#include "rubynho.h"
#include <assert.h>
#include <string.h>

#ifndef RN_STRESS_CASES
#define RN_STRESS_CASES 2000u
#endif

static uint32_t next_word(uint32_t *seed)
{
    *seed = *seed * UINT32_C(1664525) + UINT32_C(1013904223);
    return *seed;
}

int main(void)
{
    static const char *const snippets[] = {
        "{id:3, data:[0,3,4]} => {id:,data:[*,^id,k,*]}; k",
        "case {x:1}; in {x:, **r}; r; else; 0; end",
        "begin; [{}] => [{tag:}]; rescue NoMatchingPatternKeyError => e; e.key; end",
        "class Box; def initialize(x); @x=x; end; def value = @x; end; Box.new(42).value",
        "s = 'red'; h = {s=>1}; s << s; [s, h['red'], h.keys]",
        "x = 0; while x < 90; x += 1; end; x",
        "h = Hash.new { |m,k| m[k]=[] }; 10.times { |n| h[n%3] << n }; h",
        "a = []; 15.times { a = [a,a] }; p a",
        "begin; 3 / 0; rescue ZeroDivisionError => ex; puts ex.message; end",
        "def f(n, *xs); n == 0 ? xs : f(n-1, *xs, n); end; f(8)",
        "x = 2**160; [x, x * x, x.to_s(16)]",
        "a = [1,2,3]; a.map { |x| a << x; x + 1 }",
        "a = 'abc'; 10.times { a.gsub!('a') { |x| x + x } }; a.size",
        "def make(a); ->(n) { a + n }; end; make(40).call(2)",
        "x = 1; y = \"#{x + 2}\"; y.each_char { |c| p c }"
    };
    uint32_t seed = 123;
    for (unsigned n = 0; n < RN_STRESS_CASES; n++) {
        const char *source = snippets[n % (sizeof snippets / sizeof *snippets)];
        char buf[256];
        size_t len = strlen(source);
        assert(len < sizeof buf);
        memcpy(buf, source, len);
        uint32_t r = next_word(&seed) >> 8;
        if (r & 1) buf[next_word(&seed) % len] = (char)(r >> 16);
        if (r & 2) len = next_word(&seed) % len;
        rn_Config c = rn_default_config();
        c.memory_limit = 44000 + next_word(&seed) % 20000;
        c.instruction_limit = 1 + next_word(&seed) % 4000;
        c.output_limit = 128;
        /* Alternate whole collections with short incremental slices. */
        if (r & 8) c.gc_step = 1 + (r >> 4) % 32;
        c.jit = (r & 4) != 0;
        rn_State *L = rn_newstate(&c);
        if (!L) continue;
        assert(rn_pushinteger(L, 19));
        rn_Status status = rn_evalbuffer(L, buf, len, "stress.rb");
        assert(rn_status(L) == status);
        assert(rn_gettop(L) == (status == RN_OK ? 2 : 1));
        assert(rn_tointeger(L, 1) == 19);
        rn_gc(L);
        assert(rn_stats(L).peak_memory <= c.memory_limit);
        rn_close(L);
    }
    return 0;
}
