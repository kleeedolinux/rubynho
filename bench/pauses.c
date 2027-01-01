/* Measure actual host call durations, including time spent in free().
 * Run on an idle machine. The collector makes no wall-clock guarantees. */
#define _POSIX_C_SOURCE 200809L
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
    if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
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
    if (!refs) exit(1);
    double longest[TRIALS], releases[TRIALS], total[TRIALS];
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
        double worst = 0, released = 0, cycle = 0;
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
            if (elapsed > worst) worst = elapsed;
            cycle += elapsed;
            if (++step > 100000) exit(1);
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
        longest[trial] = worst;
        releases[trial] = released;
        total[trial] = cycle;
    }
    free(refs);
    qsort(longest, TRIALS, sizeof(double), cmp);
    qsort(releases, TRIALS, sizeof(double), cmp);
    qsort(total, TRIALS, sizeof(double), cmp);
    printf("Median of %d cycles, %d rooted sprites, %d releases, work=%d\n",
           TRIALS, SPRITES, RELEASES, WORK);
    printf("longest=%.2f us  releases=%.2f us  total=%.2f us\n",
           longest[TRIALS/2], releases[TRIALS/2], total[TRIALS/2]);
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--game")) {
        game();
        return 0;
    }
    if (argc != 1) {
        fputs("usage: pauses [--game]\n", stderr);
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
