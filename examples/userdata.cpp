#include "rubynho.h"

#include <cinttypes>
#include <cstddef>
#include <cstdio>
#include <new>

namespace {
struct Counter {
    std::int64_t value;
    bool &destroyed;

    explicit Counter(bool &flag) noexcept : value(40), destroyed(flag) {}
    ~Counter() noexcept { destroyed = true; }
};
static_assert(alignof(Counter) <= alignof(std::max_align_t));

extern "C" void destroy_counter(void *bytes, std::size_t size) noexcept {
    if (size == sizeof(Counter))
        std::launder(static_cast<Counter *>(bytes))->~Counter();
}

const rn_UserType counter_type{"Counter", destroy_counter};

extern "C" int advance_counter(rn_State *L) noexcept {
    void *bytes = nullptr;
    if (rn_gettop(L) != 1) return rn_error(L, "advance expects one counter");
    if (!rn_checkpayload(L, 1, &counter_type, sizeof(Counter), &bytes)) return -1;
    auto &counter = *std::launder(static_cast<Counter *>(bytes));
    if (counter.value == INT64_MAX) return rn_error(L, "counter overflow");
    return rn_pushinteger(L, ++counter.value) ? 1 : -1;
}

extern "C" int read_counter(rn_State *L) noexcept {
    void *bytes = nullptr;
    if (rn_gettop(L) != 1) return rn_error(L, "value takes no arguments");
    if (!rn_checkpayload(L, 1, &counter_type, sizeof(Counter), &bytes)) return -1;
    const auto &counter = *std::launder(static_cast<Counter *>(bytes));
    return rn_pushinteger(L, counter.value) ? 1 : -1;
}

constexpr rn_UserMethod methods[] = {
    {"advance", advance_counter},
    {"value", read_counter},
};
} // namespace

int main() {
    bool destroyed = false;
    rn_State *L = rn_open();
    if (!L) return 1;

    void *bytes = rn_newuserdata(L, sizeof(Counter), &counter_type);
    if (bytes) ::new (bytes) Counter(destroyed);
    const bool ok = bytes && rn_setglobal(L, "$counter")
        && rn_setusermethods(L, &counter_type, methods, sizeof methods / sizeof *methods)
        && rn_eval(L, "$counter.advance; $counter.advance; $counter.value") == RN_OK
        && rn_isinteger(L, -1) && rn_tointeger(L, -1) == 42;
    if (ok) std::printf("%" PRId64 "\n", rn_tointeger(L, -1));
    else std::fprintf(stderr, "%s\n", rn_lasterror(L));
    rn_close(L);
    return ok && destroyed ? 0 : 1;
}
