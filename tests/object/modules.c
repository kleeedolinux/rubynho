#include "object/object.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

/* The same method has a different super target in each consumer. Reopen
 * the module after both inclusions to exercise live updates and GC. */
static const char setup[] =
    "module Steps; end\n"
    "class Base; def n; 10; end; end\n"
    "class Other; def n; 30; end; end\n"
    "class First < Base; include Steps; include Steps; end\n"
    "class Second < Other; include Steps; end\n"
    "module Extra; def n; super() + 1; end; end\n"
    "module Steps; include Extra; end\n";

static void yes(rn_State *L, const char *expr)
{
    assert(rn_eval(L, expr) == RN_OK);
    assert(rn_type(L, -1) == RN_BOOL && rn_toboolean(L, -1));
    assert(rn_pop(L, 1));
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L && rn_eval(L, setup) == RN_OK);
    rn_gc(L);
    yes(L, "Object.include?(Kernel) && Array.include?(Enumerable) && "
           "Hash.include?(Enumerable) && Range.include?(Enumerable) && "
           "Enumerator.include?(Enumerable)");
    yes(L, "First.new.n + Second.new.n == 42");
    yes(L, "First.superclass == Base");
    yes(L, "First.included_modules[1] == Extra");
    yes(L, "Second.include?(Extra)");
    assert(rn_eval(L, "module Extra; include Steps; end") == RN_ARGUMENT);
    yes(L, "First.new.n == 11");

    yes(L, "module Hook; def self.included(base); "
           "@seen = (@seen || 0) + 1 if base.include?(Hook); end; "
           "def self.count; @seen; end; end; "
           "class Watched; include Hook; include Hook; end; Hook.count == 2");
    assert(rn_eval(L, "module Broken; def self.included; end; end; "
                      "class Watched; include Broken; end") == RN_ARGUMENT);
    yes(L, "Watched.include?(Broken)");
    assert(rn_eval(L, "module Recursive; def self.included(base); "
                      "base.include(Recursive); end; end; "
                      "class Watched; include Recursive; end") == RN_LIMIT);
    yes(L, "Watched.include?(Recursive)");

    /* Reject a mixin whose update cannot finish. The initial insertion must
     * be rolled back even if quota exhaustion happens mid-propagation. */
    assert(rn_eval(L, "module Third; end; Third") == RN_OK);
    Value mod = L->stack[L->top - 1];
    assert(rn_eval(L, "Steps") == RN_OK);
    Value steps = L->stack[L->top - 1];
    String *include = rn_string(L, "include", 7);
    assert(include);
    Value result;
    L->remaining = 4;
    assert(!obj_module_method(L, steps, include, 1, &mod, rn_nil(), &result));
    assert(rn_status(L) == RN_LIMIT);
    rn_clearerror(L);
    rn_gc(L);
    yes(L, "!Steps.include?(Third)");
    yes(L, "!Second.include?(Third)");
    rn_close(L);
    return 0;
}
