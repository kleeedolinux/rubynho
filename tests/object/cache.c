#include "rubynho.h"
#include <assert.h>

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    /* Reuse the exact same call site before and after every change. */
    assert(rn_eval(L,
        "class Base; def price = 1; end; class Item < Base; end;"
        "def cost(x) = x.price; item = Item.new; a = cost(item);"
        "class Base; def price = 2; end; b = cost(item);"
        "module Sale; def price = 3; end; class Item; include Sale; end;"
        "c = cost(item); def item.price = 4; d = cost(item);"
        "a*1000 + b*100 + c*10 + d") == RN_OK);
    assert(rn_tointeger(L, -1) == 1234);
    rn_gc(L);
    assert(rn_eval(L, "cost(Item.new)") == RN_OK && rn_tointeger(L, -1) == 3);
    assert(rn_eval(L,
        "def get(x) = x[0]; a = get([5]); class Array; def [](i) = 7; end;"
        "a*10 + get([5])") == RN_OK);
    assert(rn_tointeger(L, -1) == 57);
    rn_close(L);
    return 0;
}
