#include "internal.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>

/* Frozen wire example from --compile-compact -e '6 * 7'. */
static const uint8_t golden[] = {
    'R','N','Y','B',2,0,0,0, 2,'-','e',6,'<','m','a','i','n','>',
    0,0,0,0,0,4,2, 4,0x44,1,0x12,0x32,3,12,3,14,
    0x44,0xb4,0xe2,0x92,0xca,0x03,0x22,0x6d
};

static void seal(uint8_t *s, size_t len)
{
    assert(len >= 8);
    uint64_t h = rn_string_hash((const char *)s, len - 8);
    for (size_t i = len - 8; i < len; ++i, h >>= 8) s[i] = (uint8_t)h;
}

static void reject(rn_State *L, uint8_t *image, size_t len)
{
    seal(image, len);
    assert(rn_loadbytecode(L, image, len) == RN_BYTECODE);
    assert(rn_gettop(L) == 1 && rn_tointeger(L, 1) == 77);
    rn_gc(L);
}

static void malformed(rn_State *L)
{
    uint8_t data[96];
    assert(rn_pushinteger(L, 77));
    size_t used = rn_stats(L).memory_used;
    for (size_t len = 8; len < sizeof golden; ++len) {
        memcpy(data, golden, len);
        reject(L, data, len);
    }
    /* Keep the rest of the image intact, including all following bytes. */
    const struct { unsigned offset, length; uint8_t bytes[12]; } cases[] = {
        {4,1,{3}}, {6,1,{1}}, {8,2,{130,0}}, {8,5,{128,128,128,128,16}},
        {23,5,{255,255,255,255,15}}, {24,5,{255,255,255,255,15}},
        {25,1,{OP_POP}}, {25,2,{132,0}}, {25,2,{132,128}}, {25,2,{132,96}},
        {25,3,{132,64,1}}, {25,3,{132,64,2}}, {25,3,{132,16,0}},
        {25,5,{132,16,128,128,4}}, {27,1,{0}}, {27,2,{129,0}},
        {27,5,{128,128,128,128,16}}, {31,2,{140,0}},
        {31,10,{128,128,128,128,128,128,128,128,128,2}},
        {31,11,{128,128,128,128,128,128,128,128,128,128,1}}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        size_t pos = cases[i].offset, n = cases[i].length;
        memcpy(data, golden, pos);
        memcpy(data + pos, cases[i].bytes, n);
        memcpy(data + pos + n, golden + pos + 1, sizeof golden - pos - 1);
        reject(L, data, sizeof golden + n - 1);
    }
    assert(rn_stats(L).memory_used == used);
    assert(rn_loadbytecode(L, golden, sizeof golden) == RN_OK);
    assert(rn_pcall(L, 0) == RN_OK && rn_tointeger(L, -1) == 42);
    assert(rn_settop(L, 0));
}

static void buffers(rn_State *L)
{
    size_t len = 99;
    uint8_t data[256] = {0};
    assert(rn_loadbuffer(L, "6 * 7", 5, "-e") == RN_OK);
    assert(!rn_dumpbuffer(L, 1, RN_BC_COMPACT, NULL, 1, &len));
    assert(rn_status(L) == RN_API && len == 99);
    assert(!rn_dumpbuffer(L, 1, RN_BC_COMPACT, data, 1, NULL));
    assert(rn_status(L) == RN_API);
    assert(!rn_dumpbuffer(L, 1, (rn_BytecodeFormat)0, NULL, 0, &len));
    assert(rn_status(L) == RN_API && len == 99);
    assert(rn_dumpbuffer(L, -1, RN_BC_COMPACT, NULL, 0, &len));
    assert(len == sizeof golden);
    for (size_t i = 0; i < len; ++i) {
        memset(data, 0xa5, sizeof data);
        size_t needed = 0;
        assert(!rn_dumpbuffer(L, 1, RN_BC_COMPACT, data + 1, i, &needed));
        assert(rn_status(L) == RN_LIMIT && needed == len && rn_gettop(L) == 1);
        assert(data[0] == 0xa5 && data[i + 1] == 0xa5);
    }
    assert(rn_dumpbuffer(L, 1, RN_BC_COMPACT, data, len, &len));
    assert(len == sizeof golden && !memcmp(data, golden, len));
    assert(rn_dumpbuffer(L, 1, RN_BC_V1, data, sizeof data, &len) && len == 123);
    assert(rn_loadbytecode(L, data, len) == RN_OK);
    assert(rn_dumpbuffer(L, 2, RN_BC_COMPACT, data, sizeof data, &len));
    assert(len == sizeof golden && !memcmp(data, golden, len));
    rn_interrupt(L, true);
    assert(!rn_dumpbuffer(L, 1, RN_BC_COMPACT, NULL, 0, &len) && rn_status(L) == RN_LIMIT);
    rn_interrupt(L, false);
    rn_clearerror(L);
    assert(rn_settop(L, 0));
}

static void limits(rn_State *L)
{
    uint8_t data[512];
    size_t n;
    assert(rn_loadstring(L, "1") == RN_OK);
    Function *f = L->stack[0].as.fn;
    assert(f->count == 2 && f->const_count == 1);
    static const int64_t values[] = {INT64_MIN, INT64_MAX, -65, -64, -1, 0, 63, 64, 128};
    for (size_t i = 0; i < sizeof values / sizeof *values; ++i) {
        f->constants[0] = rn_int(values[i]);
        f->code[0].line = UINT32_MAX;
        f->code[1].line = 0;
        assert(rn_dumpbuffer(L, 1, RN_BC_COMPACT, data, sizeof data, &n));
        assert(rn_loadbytecode(L, data, n) == RN_OK);
        Function *copy = L->stack[1].as.fn;
        assert(copy->code[0].line == UINT32_MAX && copy->code[1].line == 0);
        assert(rn_pcall(L, 0) == RN_OK && rn_tointeger(L, 2) == values[i]);
        assert(rn_pop(L, 1));
    }
    assert(rn_pop(L, 1));
}

static void large(rn_State *L)
{
    char source[8192];
    size_t pos = 0;
    for (unsigned i = 0; i < 500; ++i) {
        int added = snprintf(source + pos, sizeof source - pos, "v = %u\n", i);
        assert(added > 0 && (size_t)added < sizeof source - pos);
        pos += (size_t)added;
    }
    strcpy(source + pos, "[1,2,3].map { |n| v + n }.sum");
    assert(rn_loadstring(L, source) == RN_OK);
    uint8_t data[32768], copy[32768];
    size_t n, original, needed;
    assert(rn_dumpbuffer(L, 1, RN_BC_V1, NULL, 0, &original));
    assert(rn_dumpbuffer(L, 1, RN_BC_COMPACT, data, sizeof data, &n));
    assert(n > 2048 && n < original / 2);
    memset(copy, 0, sizeof copy);
    assert(!rn_dumpbuffer(L, 1, RN_BC_COMPACT, copy, 1024, &needed));
    assert(needed == n && rn_status(L) == RN_LIMIT);
    assert(!memcmp(copy, data, 1024) && !copy[1024]);
    assert(rn_loadbytecode(L, data, n) == RN_OK);
    assert(rn_dumpbuffer(L, -1, RN_BC_COMPACT, copy, n, &needed));
    assert(needed == n && !memcmp(copy, data, n));
    assert(rn_pcall(L, 0) == RN_OK && rn_tointeger(L, -1) == 1503);
    assert(rn_settop(L, 0));
    rn_gc(L);
    size_t base = rn_stats(L).memory_used;
    L->config.memory_limit = base + 4096;
    assert(rn_loadbytecode(L, data, n) == RN_MEMORY && rn_gettop(L) == 0);
    rn_gc(L);
    assert(rn_stats(L).memory_used == base);
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    malformed(L);
    buffers(L);
    limits(L);
    large(L);
    rn_close(L);
    return 0;
}
