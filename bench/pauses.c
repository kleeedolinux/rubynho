/* Measure actual host call durations, including time spent in free().
 * Run on an idle machine. The collector makes no wall-clock guarantees. */
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif
#include "rubynho.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { COUNT = 25000, TRIALS = 21, WORK = 32 };
typedef struct { double longest, total; size_t steps; } Sample;

static double clock_us(void)
{
    struct timespec t;
#ifdef CLOCK_MONOTONIC_RAW
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &t)) exit(1);
#else
    if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
#endif
    return t.tv_sec * 1000000.0 + t.tv_nsec / 1000.0;
}

static Sample measure(bool incremental)
{
    rn_State *L = rn_open();
    if (!L) exit(1);
    for (int slot = 1; slot <= 2; ++slot) {
        if (!rn_newarray(L)) exit(1);
        for (int i = 0; i < COUNT; ++i)
            if (!rn_pushstring(L, "entity") || !rn_seti(L, slot, i)) exit(1);
    }
    rn_gc(L);
    size_t live = rn_stats(L).memory_used;
    if (!rn_pop(L, 1)) exit(1);
    Sample s = {0};
    bool done;
    do {
        double start = clock_us();
        if (incremental) done = rn_gcstep(L, WORK);
        else {
            rn_gc(L);
            done = true;
        }
        double duration = clock_us() - start;
        if (duration > s.longest) s.longest = duration;
        s.total += duration;
        if (++s.steps > 100000) exit(1);
    } while (!done);
    if (rn_stats(L).memory_used >= live || rn_len(L, 1) != COUNT ||
        !rn_geti(L, 1, COUNT - 1) || rn_len(L, -1) != 6) exit(1);
    rn_close(L);
    return s;
}

static int cmp(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* A game keeps object handles across frames. Time releasing a handle
 * and advancing the collector together, including work outside rn_gcstep. */
static void game(void)
{
    enum { SPRITES = 16384, RELEASES = 128, STRIDE = SPRITES / RELEASES };
    rn_Ref *refs = malloc(sizeof(*refs) * SPRITES);
    enum { MAX_STEPS = 100000 };
    double *times = malloc(sizeof(*times) * MAX_STEPS);
    if (!refs || !times) exit(1);
    double longest[TRIALS], p99[TRIALS], releases[TRIALS], total[TRIALS];
    for (int trial = -1; trial < TRIALS; ++trial) {
        rn_Config config = rn_default_config();
        config.gc_step = WORK;
        rn_State *L = rn_newstate(&config);
        if (!L || rn_eval(L,
            "class Sprite; attr_reader :x; def initialize(i); @x=i; end; end; "
            "Array.new(16384) { |i| Sprite.new(i) }") != RN_OK ||
            rn_len(L, 1) != SPRITES) exit(1);
        for (size_t i = 0; i < SPRITES; ++i) {
            if (!rn_geti(L, 1, (int64_t)i)) exit(1);
            refs[i] = rn_ref(L, -1);
            if (refs[i] == RN_NOREF || !rn_pop(L, 1)) exit(1);
        }
        if (!rn_pop(L, 1)) exit(1);
        rn_gc(L);
        if (rn_gcstep(L, 1)) exit(1); /* start from a stable root snapshot */
        double released = 0, cycle = 0;
        size_t step = 0;
        bool done;
        do {
            double start = clock_us();
            if (step < RELEASES) {
                if (!rn_unref(L, refs[step * STRIDE])) exit(1);
                released += clock_us() - start;
            }
            done = rn_gcstep(L, WORK);
            double elapsed = clock_us() - start;
            if (step >= MAX_STEPS) exit(1);
            times[step++] = elapsed;
            cycle += elapsed;
        } while (!done);
        if (step < RELEASES || rn_stats(L).gc_max_step > WORK) exit(1);
        rn_gc(L);
        if (!rn_getref(L, refs[SPRITES - 1]) || rn_callmethod(L, "x", 0) != RN_OK ||
            rn_tointeger(L, -1) != SPRITES - 1) exit(1);
        for (size_t i = 0; i < RELEASES; ++i) {
            if (rn_getref(L, refs[i * STRIDE]) || rn_status(L) != RN_API) exit(1);
            rn_clearerror(L);
        }
        rn_close(L);
        if (trial < 0) continue;
        qsort(times, step, sizeof *times, cmp);
        /* Nearest rank. Sort outside the timed interval. */
        p99[trial] = times[(99 * step - 1) / 100];
        longest[trial] = times[step - 1];
        releases[trial] = released;
        total[trial] = cycle;
    }
    free(times);
    free(refs);
    qsort(p99, TRIALS, sizeof(double), cmp);
    qsort(longest, TRIALS, sizeof(double), cmp);
    qsort(releases, TRIALS, sizeof(double), cmp);
    qsort(total, TRIALS, sizeof(double), cmp);
    printf("Median of %d cycles, %d rooted sprites, %d releases, work=%d\n",
           TRIALS, SPRITES, RELEASES, WORK);
    printf("p99=%.2f us  longest=%.2f us  releases=%.2f us  total=%.2f us\n",
           p99[TRIALS/2], longest[TRIALS/2], releases[TRIALS/2], total[TRIALS/2]);
}

/* Keep the array on the API stack. Measure the same live object graph
 * after an explicit full collection and through a new incremental cycle. */
static void heap(void)
{
    static const unsigned fields[] = {0, 1, 2, 4, 8, 9};
    puts("16384 sprites, 32 units per step");
    printf("%8s%15s%12s\n", "fields", "live bytes", "steps");
    for (size_t row = 0; row < sizeof fields / sizeof *fields; ++row) {
        rn_Config cfg = rn_default_config();
        cfg.memory_limit = 64 * 1024 * 1024;
        cfg.gc_step = WORK;
        rn_State *L = rn_newstate(&cfg);
        if (!L) exit(1);
        char code[256];
        unsigned n = fields[row];
        int len = snprintf(code, sizeof code,
                           "class Sprite; def initialize(i); %.*s; end; end; "
                           "Array.new(16384) { |i| Sprite.new(i) }",
                           n ? (int)(5 * n - 1) : 0,
                           "@a=i;@b=i;@c=i;@d=i;@e=i;@f=i;@g=i;@h=i;@j=i");
        if (len <= 0 || (size_t)len >= sizeof code || rn_eval(L, code) != RN_OK ||
            rn_len(L, 1) != 16384) exit(1);
        rn_gc(L);
        size_t live = rn_stats(L).memory_used;
        size_t steps = 1;
        while (!rn_gcstep(L, WORK))
            if (++steps > 100000) exit(1);
        if (!rn_geti(L, 1, 16383) || rn_callmethod(L, "instance_variables", 0) != RN_OK ||
            rn_len(L, -1) != n || rn_stats(L).gc_max_step > WORK) exit(1);
        printf("%8u%15zu%12zu\n", n, live, steps);
        rn_close(L);
    }
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--heap")) {
        heap();
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--game")) {
        game();
        return 0;
    }
    if (argc != 1) {
        fputs("usage: pauses [--game|--heap]\n", stderr);
        return 2;
    }
    double longest[2][TRIALS], total[2][TRIALS];
    size_t steps[2];
    for (int i = 0; i <= TRIALS; ++i) {
        for (int j = 0; j < 2; ++j) {
            int mode = (i + j) % 2;
            Sample s = measure(mode != 0);
            if (!i) continue;
            longest[mode][i-1] = s.longest;
            total[mode][i-1] = s.total;
            steps[mode] = s.steps;
        }
    }
    printf("Median of %d cycles, %d live and %d dead strings, work=%d\n",
           TRIALS, COUNT, COUNT, WORK);
    for (int i = 0; i < 2; ++i) {
        qsort(longest[i], TRIALS, sizeof(double), cmp);
        qsort(total[i], TRIALS, sizeof(double), cmp);
        printf("%s  calls=%zu  longest=%.2f us  total=%.2f us\n",
               i ? "step" : "full", steps[i], longest[i][TRIALS/2], total[i][TRIALS/2]);
    }
    return 0;
}
