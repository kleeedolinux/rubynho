#include "rubynho.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #x); \
    exit(EXIT_FAILURE); \
} } while (0)

typedef struct {
    uint8_t bytes[8192];
    size_t used;
} Image;

static bool append(void *data, const void *bytes, size_t len)
{
    Image *image = data;
    if (len > sizeof image->bytes - image->used) return false;
    memcpy(image->bytes + image->used, bytes, len);
    image->used += len;
    return true;
}

static bool reenter(void *data, const void *bytes, size_t len)
{
    (void)bytes;
    (void)len;
    CHECK(rn_gettop(data) == 0);
    CHECK(!rn_pop(data, 0));
    return true;
}

/* Recompute the checksum after mutations to exercise the decoder itself. */
static void seal(Image *image)
{
    uint64_t h = UINT64_C(14695981039346656037);
    CHECK(image->used >= 8);
    for (size_t i = 0; i < image->used - 8; ++i)
        h = (h ^ image->bytes[i]) * UINT64_C(1099511628211);
    for (size_t i = image->used - 8; i < image->used; ++i, h >>= 8)
        image->bytes[i] = (uint8_t)h;
}

static void reject(rn_State *L, const Image *image)
{
    CHECK(rn_loadbytecode(L, image->bytes, image->used) == RN_BYTECODE);
    CHECK(rn_gettop(L) == 1 && rn_tointeger(L, 1) == 77);
    CHECK(rn_lasterror(L)[0] != 0);
    rn_gc(L);
}

static void malformed(rn_State *L, const Image *image)
{
    Image bad = *image;
    bad.bytes[4]++;
    seal(&bad);
    reject(L, &bad);
    bad = *image;
    bad.bytes[bad.used - 1] ^= 1;
    reject(L, &bad);
    bad = *image;
    memset(bad.bytes + 8, 255, 4); /* source length */
    seal(&bad);
    reject(L, &bad);
    bad = *image;
    /* v1 fixed header, two short strings, then 25 metadata bytes. */
    size_t after_source = 12u + bad.bytes[8];
    size_t flags = after_source + 4u + bad.bytes[after_source];
    CHECK(flags + 25 < bad.used - 8);
    bad.bytes[flags + 25] = 255; /* first opcode */
    seal(&bad);
    reject(L, &bad);
    bad = *image;
    memset(bad.bytes + flags + 17, 255, 4); /* code count */
    seal(&bad);
    reject(L, &bad);
    bad = *image;
    ++bad.used;
    seal(&bad);
    reject(L, &bad);
    for (size_t n = 8; n < image->used; n += 17) {
        bad = *image;
        bad.used = n;
        seal(&bad);
        reject(L, &bad);
    }
}

int main(void)
{
    char source[] =
        "class Scale\n"
        "  def self.run(values, factor: 2)\n"
        "    offset = 1\n"
        "    values.map { |v| (v + offset) * factor }.sum\n"
        "  end\n"
        "end\n"
        "n = 0\n"
        "while n < 5000; n += 1; end\n"
        "big = 184467440737095516170000000000\n"
        "h = {key: \"a\\x00b\"}\n"
        "if __FILE__ == 'library.rb' && big % 10 == 0 && h[:key].length == 3 && n == 5000\n"
        "  ::Scale.run([1,2,3], factor: 3) + (7.5 * 2).to_i\n"
        "else\n"
        "  0\n"
        "end";
    rn_State *L = rn_open();
    Image original = {0}, copy = {0};
    CHECK(L && rn_pushinteger(L, 77));
    CHECK(rn_loadbuffer(L, source, sizeof source - 1, "library.rb") == RN_OK);
    memset(source, 0, sizeof source);
    rn_gc(L);
    CHECK(!rn_dump(L, 0, append, &copy) && rn_status(L) == RN_API);
    CHECK(!rn_dump(L, 1, append, &copy) && rn_status(L) == RN_TYPE);
    CHECK(!rn_dump(L, 2, NULL, NULL) && rn_status(L) == RN_API);
    CHECK(!rn_dump(L, -1, reenter, L) && rn_status(L) == RN_API);
    copy.used = sizeof copy.bytes;
    CHECK(!rn_dump(L, -1, append, &copy) && rn_status(L) == RN_API);
    CHECK(rn_dump(L, 2, append, &original));
    CHECK(original.used > 64 && !memcmp(original.bytes, "RNYB\1\0\0\0", 8));
    CHECK(rn_gettop(L) == 2 && rn_pushvalue(L, -1));
    CHECK(rn_pcall(L, 0) == RN_OK && rn_tointeger(L, -1) == 42);
    copy.used = 0;
    CHECK(rn_dump(L, -2, append, &copy));
    CHECK(copy.used == original.used && !memcmp(copy.bytes, original.bytes, copy.used));
    rn_close(L);

    rn_Config config = rn_default_config();
    config.instruction_limit = 1;
    L = rn_newstate(&config);
    CHECK(L && rn_loadbytecode(L, original.bytes, original.used) == RN_LIMIT);
    CHECK(rn_gettop(L) == 0);
    rn_close(L);

    L = rn_open();
    CHECK(L && rn_pushinteger(L, 77));
    CHECK(rn_loadbytecode(L, NULL, 0) == RN_API);
    CHECK(rn_loadbytecode(L, original.bytes, SIZE_MAX) == RN_LIMIT);
    rn_interrupt(L, true);
    CHECK(rn_loadbytecode(L, original.bytes, original.used) == RN_LIMIT);
    rn_interrupt(L, false);
    malformed(L, &original);
    CHECK(rn_loadbytecode(L, original.bytes, original.used) == RN_OK);
    CHECK(rn_gettop(L) == 2 && rn_type(L, -1) == RN_FUNCTION);
    copy.used = 0;
    CHECK(rn_dump(L, -1, append, &copy));
    CHECK(copy.used == original.used && !memcmp(copy.bytes, original.bytes, copy.used));
    memset(original.bytes, 0, original.used);
    rn_gc(L);
    CHECK(rn_pcall(L, 0) == RN_OK && rn_tointeger(L, -1) == 42);
    CHECK(rn_gettop(L) == 2 && rn_tointeger(L, 1) == 77);
    rn_close(L);
    return 0;
}
