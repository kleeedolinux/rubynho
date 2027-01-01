/* Measure actual host call durations, including time spent in free().
 * Run on an idle machine. The collector makes no wall-clock guarantees. */
#define _POSIX_C_SOURCE 200809L
#include "rubynho.h"
#include <stdio.h>
#include <stdlib.h>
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

int main(void)
{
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
