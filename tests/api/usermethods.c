#include "internal.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const rn_UserType widget = {"Widget", NULL};
static const rn_UserType other = {"Widget", NULL};
static int one(rn_State *L) { return rn_pushinteger(L, 1) ? 1 : -1; }
static int two(rn_State *L) { return rn_pushinteger(L, 2) ? 1 : -1; }

static void expect(rn_State *L, int64_t result) {
    int top = rn_gettop(L);
    assert(rn_pushvalue(L, 1) && rn_pcall(L, 0) == RN_OK);
    assert(rn_gettop(L) == top + 1 && rn_isinteger(L, -1));
    assert(rn_tointeger(L, -1) == result && rn_pop(L, 1));
}

static void install(rn_State *L, const rn_UserType *type) {
    assert(rn_newuserdata(L, 0, type) && rn_setglobal(L, "$w"));
}

static void binding(void) {
    rn_State *L = rn_open(), *isolated = rn_open();
    char name[] = "first";
    rn_UserMethod initial[] = {{name, one}, {"second", two}};
    const rn_UserMethod change[] = {
        {"first", NULL}, {"third", two}, {"second", NULL}, {"first", two},
        {"third", NULL}, {"absent", NULL}, {"third", one}
    };
    assert(L && isolated);
    install(L, &widget);
    install(isolated, &widget);
    assert(rn_loadstring(L, "$w.first * 10 + ($w.respond_to?(:second) ? $w.second : $w.third)") == RN_OK);
    assert(rn_setusermethods(L, &widget, initial, COUNT(initial)));
    name[0] = 'X';
    initial[1].fn = one;
    expect(L, 12);
    assert(rn_eval(isolated, "$w.first") == RN_NAME);
    assert(rn_setusermethods(L, &other, change, COUNT(change)));
    expect(L, 12);
    install(L, &other);
    expect(L, 21);
    install(L, &widget);
    assert(rn_setusermethods(L, &widget, change, COUNT(change)));
    rn_gc(L);
    expect(L, 21);
    rn_close(isolated);
    rn_close(L);
}

static void rollback(void) {
    rn_State *L = rn_open();
    const rn_UserMethod initial[] = {{"first", one}, {"second", two}};
    const rn_UserMethod invalid[] = {{"first", two}, {"new", one}, {"second", NULL}, {"", two}};
    const rn_UserMethod update[] = {{"first", two}, {"second", NULL}, {"new", one}, {"more", two}};
    const rn_UserMethod remove[] = {{"first", NULL}, {"second", NULL}};
    assert(L && rn_setusermethods(L, &widget, NULL, 0));
    assert(!rn_setusermethods(L, NULL, initial, COUNT(initial)) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(!rn_setusermethods(L, &widget, NULL, 2) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(!rn_setusermethods(L, &widget, initial, SIZE_MAX) && rn_status(L) == RN_API);
    rn_clearerror(L);
    install(L, &widget);
    assert(rn_loadstring(L, "$w.respond_to?(:new) ? 0 : $w.first * 10 + $w.second") == RN_OK);
    rn_gc(L);
    size_t idle = rn_stats(L).memory_used;
    size_t limit = L->config.memory_limit;
    assert(rn_setusermethods(L, &widget, initial, COUNT(initial)));
    size_t used = rn_stats(L).memory_used;
    assert(used > idle && rn_setusermethods(L, &widget, remove, COUNT(remove)));
    assert(!L->user_methods && rn_stats(L).memory_used == idle);

    /* The new records fit, but publishing the first table does not. */
    L->config.memory_limit = used - 1;
    assert(!rn_setusermethods(L, &widget, initial, COUNT(initial)));
    assert(rn_status(L) == RN_MEMORY && !L->user_methods && rn_stats(L).memory_used == idle);
    rn_clearerror(L);
    L->config.memory_limit = limit;
    assert(rn_setusermethods(L, &widget, initial, COUNT(initial)));
    assert(!rn_setusermethods(L, &widget, invalid, COUNT(invalid)));
    assert(rn_status(L) == RN_API && rn_stats(L).memory_used == used);
    rn_clearerror(L);
    expect(L, 12);
    rn_gc(L);

    /* Permit exactly one new registration. A failed second addition
     * cannot publish earlier replacements, removals or copied names. */
    assert(rn_setusermethod(L, &widget, "new", one));
    size_t partial = rn_stats(L).memory_used;
    assert(rn_setusermethod(L, &widget, "new", NULL));
    size_t before = rn_stats(L).memory_used;
    assert(partial > before);
    L->config.memory_limit = partial;
    assert(!rn_setusermethods(L, &widget, update, COUNT(update)));
    assert(rn_status(L) == RN_MEMORY && rn_stats(L).memory_used == before);
    assert(rn_gettop(L) == 1);
    rn_clearerror(L);
    L->config.memory_limit = limit;
    expect(L, 12);
    L->config.memory_limit = rn_stats(L).memory_used;
    assert(rn_setusermethods(L, &widget, remove, COUNT(remove)) && !L->user_methods);
    rn_close(L);
}

static int finished;
static void finalize(void *bytes, size_t size) {
    assert(size == 1 && *(unsigned char *)bytes == 42);
    ++finished;
}
static const rn_UserType live = {"Widget", finalize};

static int retire(rn_State *L) {
    const rn_UserMethod methods[] = {{"x", NULL}, {"y", two}};
    void *ptr = NULL;
    assert(rn_checkpayload(L, 1, &live, 1, &ptr));
    assert(rn_setusermethods(L, &live, methods, COUNT(methods)));
    assert(rn_settop(L, 0));
    rn_gc(L);
    assert(!finished && *(unsigned char *)ptr == 42);
    return one(L);
}

static void hot_lookup(void) {
    rn_State *L = rn_open();
    rn_UserType types[16] = {{0}};
    const rn_UserMethod method = {"x", two};
    assert(L && rn_pushsymbol(L, "x") && rn_newuserdata(L, 0, &widget));
    assert(rn_setusermethod(L, &widget, "x", one));
    for (size_t i = 0; i < COUNT(types); ++i)
        assert(rn_setusermethods(L, &types[i], &method, 1));
    for (int cold = 1; cold >= 0; --cold) {
        uint64_t start = rn_stats(L).instructions;
        assert(rn_pushvalue(L, 2) && rn_callmethodat(L, 1, 0) == RN_OK);
        assert(rn_tointeger(L, -1) == 1 && rn_pop(L, 1));
        assert(rn_stats(L).instructions - start == 16);
    }
    L->config.instruction_limit = 15;
    assert(rn_pushvalue(L, 2) && rn_callmethodat(L, 1, 0) == RN_LIMIT);
    rn_clearerror(L);
    L->config.instruction_limit = 16;
    assert(rn_setusermethods(L, &widget, &method, 1));
    assert(rn_pushvalue(L, 2) && rn_callmethodat(L, 1, 0) == RN_OK);
    assert(rn_tointeger(L, -1) == 2 && rn_pop(L, 1));
    /* Prepending seven matches for other descriptors raises the cost
     * from 16 to 24. The cached callback still exists, but its cost changed. */
    rn_UserType extra[7] = {{0}};
    for (size_t i = 0; i < COUNT(extra); ++i)
        assert(rn_setusermethod(L, &extra[i], "x", one));
    assert(rn_pushvalue(L, 2) && rn_callmethodat(L, 1, 0) == RN_LIMIT);
    rn_clearerror(L);
    L->config.instruction_limit = 24;
    assert(rn_pushvalue(L, 2) && rn_callmethodat(L, 1, 0) == RN_OK);
    assert(rn_tointeger(L, -1) == 2 && rn_pop(L, 1));
    assert(rn_setusermethod(L, &widget, "x", NULL));
    assert(rn_pushvalue(L, 2) && rn_callmethodat(L, 1, 0) == RN_NAME);
    rn_clearerror(L);
    assert(rn_setusermethod(L, &live, "x", retire));
    unsigned char *p = rn_newuserdata(L, 1, &live);
    assert(p);
    *p = 42;
    assert(rn_callmethodat(L, 1, 0) == RN_OK && rn_tointeger(L, -1) == 1);
    rn_gc(L);
    assert(finished == 1);
    rn_close(L);
    assert(finished == 1);
}

int main(void) {
    binding();
    rollback();
    hot_lookup();
    return 0;
}
