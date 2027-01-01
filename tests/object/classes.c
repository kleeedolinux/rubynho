#include "rubynho.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

/* The inherited factory must construct the receiving subclass. Inside the
 * inherited method, constants are lexical and method calls are dynamic. */
static const char factory[] =
    "class Meter\n"
    "  STEP = 2\n"
    "  def self.build(n)\n"
    "    new(n)\n"
    "  end\n"
    "  def initialize(n)\n"
    "    @n = n\n"
    "  end\n"
    "  def tick\n"
    "    @n = @n + STEP * factor\n"
    "  end\n"
    "  def factor\n"
    "    1\n"
    "  end\n"
    "end\n"
    "class FastMeter < Meter\n"
    "  STEP = 9\n"
    "  def factor\n"
    "    3\n"
    "  end\n"
    "end\n"
    "FastMeter.build(30)";

static void tick(rn_State *L, int expected)
{
    assert(rn_pushvalue(L, 1));
    assert(rn_callmethod(L, "tick", 0) == RN_OK);
    assert(rn_isinteger(L, -1) && rn_tointeger(L, -1) == expected);
    assert(rn_pop(L, 1));
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L && rn_eval(L, factory) == RN_OK);
    assert(rn_type(L, 1) == RN_OBJECT);
    rn_gc(L);
    tick(L, 36);

    /* Neither failed construction nor a conflicting class reopening may
     * replace the host's saved receiver or invalidate its method table. */
    assert(rn_eval(L, "FastMeter.new") == RN_ARGUMENT);
    assert(rn_gettop(L) == 1);
    assert(rn_eval(L, "class FastMeter < Object; end") == RN_TYPE);
    assert(rn_gettop(L) == 1);
    assert(rn_eval(L, "FastMeter::STEP") == RN_OK);
    assert(rn_tointeger(L, -1) == 9 && rn_pop(L, 1));
    rn_gc(L);
    tick(L, 42);
    assert(rn_eval(L, "module Nested; K = 42; class Value; def read; K; end; end; end; "
                      "Nested::Value.new.read") == RN_OK);
    assert(rn_tointeger(L, -1) == 42 && rn_pop(L, 1));
    assert(rn_eval(L, "class Relay; def method_missing(n,x); [n,x]; end; "
                      "def respond_to_missing?(n, hidden); n == :answer; end; end; "
                      "r = Relay.new; r.respond_to?(:answer) && !r.respond_to?(:system) && "
                      "r.send('answer', 42) == [:answer, 42]") == RN_OK);
    assert(rn_toboolean(L, -1) && rn_pop(L, 1));

    /* A mutable name supplied by the guest must never become an alias
     * of a key in a private method, constant or instance-variable table. */
    assert(rn_eval(L, "class Bag; end; k = 'x'; Bag.attr_accessor(k); k << 'y'; "
                      "b = Bag.new; b.x = 3; v = '@n'; b.instance_variable_set(v, 4); "
                      "v << 'y'; c = 'A'; Bag.const_set(c, 35); c << 'B'; "
                      "Bag.to_s << 'z'; b.x + b.instance_variable_get(:@n) + Bag::A") == RN_OK);
    assert(rn_tointeger(L, -1) == 42 && rn_pop(L, 1));
    assert(rn_eval(L, "Bag.name.frozen? && Bag.name == 'Bag'") == RN_OK);
    assert(rn_toboolean(L, -1) && rn_pop(L, 1));
    assert(rn_eval(L, "a = []; a << a; a << :reduce; a.reduce(:reduce)") == RN_LIMIT);
    assert(rn_gettop(L) == 1);
    rn_close(L);
    return 0;
}
