#include "rubynho.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    assert(rn_eval(L, "class Point\n"
                      "  attr_accessor :x, 'y'\n"
                      "  attr_reader :read_only\n"
                      "  attr_writer :write_only\n"
                      "  def sum\n"
                      "    @x + @y + @write_only\n"
                      "  end\n"
                      "end\n"
                      "class Pixel < Point\nend\n"
                      "Pixel.new") == RN_OK);
    rn_gc(L);
    assert(rn_pushvalue(L, 1));
    assert(rn_callmethod(L, "x", 0) == RN_OK);
    assert(rn_isnil(L, -1) && rn_pop(L, 1));

    const char *setters[] = {"x=", "y=", "write_only="};
    for (int i = 0; i < 3; ++i) {
        assert(rn_pushvalue(L, 1));
        assert(rn_pushinteger(L, 13 + i));
        assert(rn_callmethod(L, setters[i], 1) == RN_OK);
        assert(rn_tointeger(L, -1) == 13 + i && rn_pop(L, 1));
    }
    rn_gc(L);
    assert(rn_pushvalue(L, 1));
    assert(rn_callmethod(L, "sum", 0) == RN_OK);
    assert(rn_tointeger(L, -1) == 42 && rn_pop(L, 1));
    assert(rn_pushvalue(L, 1));
    assert(rn_callmethod(L, "y", 0) == RN_OK);
    assert(rn_tointeger(L, -1) == 14 && rn_pop(L, 1));
    assert(rn_pushvalue(L, 1));
    assert(rn_callmethod(L, "x=", 0) == RN_ARGUMENT);
    rn_clearerror(L);
    assert(rn_pushvalue(L, 1));
    assert(rn_callmethod(L, "write_only", 0) != RN_OK);
    rn_clearerror(L);
    assert(rn_pushinteger(L, 7));
    assert(rn_callmethod(L, "read_only=", 1) != RN_OK);
    assert(rn_eval(L, "class Point; attr_reader 'x?'; end") == RN_NAME);
    assert(rn_eval(L, "class Point; attr_writer 1; end") == RN_TYPE);
    rn_close(L);
    return 0;
}
