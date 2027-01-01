#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <limits.h>
#include <string.h>

typedef struct {
    rn_State *state;
    unsigned *destroyed;
    int64_t value;
} Counter;

static void destroy(void *bytes, size_t size) {
    assert(size == sizeof(Counter));
    Counter *counter = bytes;
    assert(counter->value == 42);
    ++*counter->destroyed;

    /* A hostile finalizer retained a state pointer. No stack or VM access,
     * nested collection or recursive close should be possible here. */
    rn_State *L = counter->state;
    assert(!rn_gettop(L));
    rn_clearerror(L);
    assert(!rn_pushinteger(L, 123));
    assert(rn_eval(L, "$reentered = true") == RN_API);
    rn_gc(L);
    rn_close(L);
}

static const rn_UserType counter_type = {"Counter", destroy};
static const rn_UserType different_type = {"Counter", destroy};
static const rn_UserType raw_type = {"Buffer", NULL};

static int read_counter(rn_State *L) {
    void *payload;
    if (!rn_checkuserdata(L, 1, &counter_type, &payload)) return -1;
    assert(rn_userdatasize(L, 1) == sizeof(Counter));
    rn_gc(L);
    Counter *counter = payload;
    return rn_pushinteger(L, counter->value) ? 1 : -1;
}

static Counter *push_counter(rn_State *L, unsigned *destroyed) {
    Counter *counter = rn_newuserdata(L, sizeof(Counter), &counter_type);
    assert(counter && (uintptr_t)counter % _Alignof(max_align_t) == 0);
    *counter = (Counter){L, destroyed, 42};
    return counter;
}

static void descriptors(rn_State *L) {
    assert(!rn_newuserdata(L, 10, NULL) && rn_status(L) == RN_API);
    assert(!rn_gettop(L));
    rn_clearerror(L);
    void *empty = rn_newuserdata(L, 0, &raw_type);
    assert(empty && rn_touserdata(L, -1, &raw_type) == empty);
    assert(rn_userdatasize(L, -1) == 0 && rn_type(L, -1) == RN_USERDATA);
    assert(!strcmp(rn_typename(RN_USERDATA), "userdata"));
    assert(!rn_touserdata(L, 1, NULL));
    assert(!rn_touserdata(L, INT_MIN, &raw_type));
    assert(!rn_userdatasize(L, INT_MAX));
    void *out = empty;
    assert(!rn_checkuserdata(L, 1, &raw_type, NULL) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(!rn_checkuserdata(L, 1, NULL, &out) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(rn_pushnil(L) && !rn_touserdata(L, -1, &raw_type));
    assert(!rn_checkuserdata(L, -1, &raw_type, &out) && rn_status(L) == RN_TYPE);
    assert(out == empty);
    rn_clearerror(L);
    assert(rn_settop(L, 0));
}

static void lifetime(rn_State *L) {
    unsigned destroyed = 0;
    Counter *counter = push_counter(L, &destroyed);
    assert(!rn_touserdata(L, 1, &different_type) && rn_status(L) == RN_OK);
    void *out = NULL;
    assert(!rn_checkuserdata(L, 1, &different_type, &out) && !out);
    assert(rn_status(L) == RN_TYPE && strstr(rn_lasterror(L), "Counter"));
    rn_clearerror(L);
    assert(rn_register(L, "read_counter", read_counter));
    assert(rn_pushvalue(L, 1) && rn_setglobal(L, "$counter"));
    assert(rn_eval(L, "$counter.class == Userdata && $counter.equal?($counter)") == RN_OK);
    assert(rn_toboolean(L, -1) && rn_pop(L, 1));
    assert(rn_eval(L, "$counter.inspect") == RN_OK);
    assert(rn_isstring(L, -1) && !strcmp(rn_tostring(L, -1), "#<Userdata>"));
    assert(rn_pop(L, 1));
    assert(rn_eval(L, "Userdata.new") == RN_TYPE);
    assert(rn_eval(L, "read_counter($counter)") == RN_OK);
    assert(rn_tointeger(L, -1) == 42 && rn_pop(L, 1));
    assert(rn_eval(L, "[$counter, $counter]") == RN_OK);
    rn_Ref ref = rn_ref(L, -1);
    assert(ref != RN_NOREF && rn_settop(L, 0));
    assert(rn_pushnil(L) && rn_setglobal(L, "$counter"));
    rn_gc(L);
    assert(!destroyed && rn_getref(L, ref) && rn_geti(L, 1, 1));
    assert(rn_touserdata(L, -1, &counter_type) == counter);
    assert(rn_unref(L, ref) && rn_settop(L, 0));
    assert(rn_pushinteger(L, 1234));
    assert(rn_error(L, "prior error") == -1);
    rn_gc(L);
    rn_gc(L);
    assert(destroyed == 1 && rn_status(L) == RN_RUNTIME);
    assert(!strcmp(rn_lasterror(L), "prior error"));
    assert(rn_gettop(L) == 1 && rn_tointeger(L, 1) == 1234);
    assert(rn_eval(L, "$reentered") == RN_OK && rn_isnil(L, -1));
    assert(rn_settop(L, 0));
}

static void churn(rn_State *L) {
    unsigned destroyed = 0;
    rn_gc(L);
    size_t baseline = rn_stats(L).memory_used;
    for (int i = 0; i < 2048; ++i) {
        push_counter(L, &destroyed);
        assert(rn_pop(L, 1));
    }
    assert(destroyed > 0 && rn_status(L) == RN_OK);
    rn_gc(L);
    assert(destroyed == 2048 && rn_stats(L).memory_used == baseline);
}

static void limits(rn_State *L, size_t quota) {
    rn_gc(L);
    const size_t baseline = rn_stats(L).memory_used;
    unsigned char *bytes = rn_newuserdata(L, 511, &raw_type);
    assert(bytes && rn_userdatasize(L, -1) == 511);
    for (size_t i = 0; i < 511; ++i) assert(!bytes[i]);
    memset(bytes, 0xe3, 511);
    assert(rn_stats(L).memory_used >= baseline + 511);
    assert(rn_pop(L, 1));
    rn_gc(L);
    assert(rn_stats(L).memory_used == baseline);

    assert(!rn_newuserdata(L, SIZE_MAX, &counter_type) && rn_status(L) == RN_MEMORY);
    rn_clearerror(L);
    assert(!rn_newuserdata(L, quota, &counter_type) && rn_status(L) == RN_MEMORY);
    assert(!rn_gettop(L) && rn_stats(L).memory_used == baseline);
    rn_clearerror(L);
    while (rn_pushnil(L)) {}
    rn_clearerror(L);
    int top = rn_gettop(L);
    assert(!rn_newuserdata(L, sizeof(Counter), &counter_type));
    assert(rn_status(L) == RN_LIMIT && rn_gettop(L) == top);
    assert(rn_settop(L, 0));
    rn_clearerror(L);
}

int main(void) {
    rn_Config config = rn_default_config();
    config.memory_limit = 512u * 1024u;
    rn_State *L = rn_newstate(&config);
    assert(L);
    descriptors(L);
    lifetime(L);
    churn(L);
    limits(L, config.memory_limit);

    unsigned destroyed = 0;
    push_counter(L, &destroyed);
    assert(rn_ref(L, 1) != RN_NOREF);
    assert(rn_pushvalue(L, 1));
    rn_gc(L);
    assert(!destroyed);
    rn_close(L);
    assert(destroyed == 1);
    return 0;
}
