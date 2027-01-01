/* The library has no pthread dependency. This POSIX host checks the one API
 * operation that may run concurrently with an active script. */
#define _POSIX_C_SOURCE 200809L
#include "rubynho.h"
#include <assert.h>
#include <pthread.h>
#include <string.h>
#include <time.h>

typedef struct {
    pthread_t thread;
    bool started;
} Timer;

static void *cancel(void *arg)
{
    struct timespec delay = {0, 5000000};
    nanosleep(&delay, NULL);
    rn_interrupt(arg, true);
    return NULL;
}

static int start_timer(rn_State *L)
{
    Timer *timer = rn_userdata(L);
    if (pthread_create(&timer->thread, NULL, cancel, L) != 0)
        return rn_error(L, "cannot start watchdog");
    timer->started = true;
    return 0;
}

int main(void)
{
    for (int mode = 0; mode < 3; ++mode) {
        Timer timer = {0};
        rn_Config config = rn_default_config();
        config.jit = mode > 0;
        config.native_jit = mode > 1;
        config.instruction_limit = UINT64_C(10000000000);
        config.userdata = &timer;
        rn_State *L = rn_newstate(&config);
        assert(L && rn_register(L, "start_timer", start_timer));
        assert(rn_eval(L, "start_timer(); begin; i = 0; while i < 1; i += 0; end;"
                          "rescue; 123; end") == RN_LIMIT);
        assert(timer.started && pthread_join(timer.thread, NULL) == 0);
        assert(strstr(rn_lasterror(L), "interrupted"));
        assert(rn_gettop(L) == 0);
        assert(rn_eval(L, "42") == RN_LIMIT);
        rn_interrupt(L, false);
        assert(rn_eval(L, "6 * 7") == RN_OK && rn_tointeger(L, -1) == 42);
        rn_close(L);
    }
}
