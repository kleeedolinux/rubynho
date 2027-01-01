#include "internal.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    size_t base = rn_stats(L).memory_used;
    Array *first = rn_array(L, 1), *last = first;
    assert(first && rn_push(L, rn_obj(RN_ARRAY, first)));
    for (unsigned i = 0; i < 30000; i++) {
        Array *next = rn_array(L, 1);
        assert(next && rn_array_push(L, last, rn_obj(RN_ARRAY, next)));
        last = next;
    }
    assert(rn_array_push(L, last, rn_obj(RN_ARRAY, first)));
    size_t live = rn_stats(L).memory_used;
    rn_gc(L);
    assert(rn_stats(L).memory_used == live && last->items[0].as.array == first);
    assert(rn_pop(L, 1));
    rn_gc(L);
    assert(rn_stats(L).memory_used == base);
    rn_close(L);

    rn_Config c = rn_default_config();
    c.memory_limit = 128 * 1024;
    L = rn_newstate(&c);
    assert(L);
    assert(rn_eval(L, "i = 0; while i < 20000; a = [i, i + 1]; i += 1; end; i") == RN_OK);
    assert(rn_tointeger(L, -1) == 20000);
    assert(rn_stats(L).collections > 1 && rn_stats(L).peak_memory <= c.memory_limit);
    assert(rn_pop(L, 1));
    rn_gc(L);
    assert(rn_stats(L).memory_used == base);
    printf("heap test: idle=%zu peak=%zu collections=%zu\n",
           base, rn_stats(L).peak_memory, rn_stats(L).collections);
    rn_close(L);

    for (size_t bytes = 32000; bytes < 70000; bytes += 137) {
        c.memory_limit = bytes;
        L = rn_newstate(&c);
        if (!L) continue;
        rn_Status status = rn_eval(L, "100.times { |i| [1,2,3,i] }; 42");
        assert(status == RN_OK || status == RN_MEMORY);
        assert(rn_stats(L).peak_memory <= bytes);
        rn_clearerror(L);
        assert(rn_settop(L, 0));
        rn_gc(L);
        assert(rn_stats(L).memory_used == base);
        rn_close(L);
    }
    return 0;
}
