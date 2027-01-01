/* Compare two host calling conventions with the same Ruby method and
 * identical stack layout. Time steady-state CPU, excluding setup. */
#include "rubynho.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { COUNT = 100000, TRIALS = 21 };
typedef struct {
    uint64_t work, collections;
    size_t extra;
    double ns;
} Sample;

static Sample run(bool symbol)
{
    rn_State *L = rn_open();
    if (!L || !rn_pushsymbol(L, "tick") ||
        rn_eval(L, "class Scene; def tick(n) = n + 1; end; Scene.new") != RN_OK)
        exit(EXIT_FAILURE);
    rn_gc(L);
    rn_Stats before = rn_stats(L);
    clock_t start = clock();
    for (int i = 0; i < COUNT; ++i) {
        if (!rn_pushvalue(L, 2) || !rn_pushinteger(L, i)) exit(EXIT_FAILURE);
        rn_Status status = symbol ? rn_callmethodat(L, 1, 1) : rn_callmethod(L, "tick", 1);
        if (status != RN_OK || rn_tointeger(L, -1) != i + 1 || !rn_pop(L, 1))
            exit(EXIT_FAILURE);
    }
    clock_t end = clock();
    if (start == (clock_t)-1 || end == (clock_t)-1 || end < start || rn_gettop(L) != 2)
        exit(EXIT_FAILURE);
    rn_Stats after = rn_stats(L);
    rn_close(L);
    return (Sample){
        .work = after.instructions - before.instructions,
        .collections = after.collections - before.collections,
        .extra = after.peak_memory - before.peak_memory,
        .ns = (end - start) * 1e9 / (COUNT * (double)CLOCKS_PER_SEC)
    };
}

static int compare(const void *a, const void *b)
{
    double x = ((const Sample *)a)->ns, y = ((const Sample *)b)->ns;
    return (x > y) - (x < y);
}

int main(void)
{
    Sample rows[2][TRIALS];
    for (int i = 0; i < TRIALS; ++i) {
        int first = i % 2;
        rows[first][i] = run(first != 0);
        rows[1 - first][i] = run(!first);
        if (rows[0][i].work != rows[1][i].work) return EXIT_FAILURE;
    }
    printf("Median CPU trial of %d alternating pairs, %d calls each\n", TRIALS, COUNT);
    for (int mode = 0; mode < 2; ++mode) {
        qsort(rows[mode], TRIALS, sizeof(Sample), compare);
        Sample s = rows[mode][TRIALS / 2];
        printf("%s %.1f ns/call, %" PRIu64 " collections, %zu B peak increase, "
               "%" PRIu64 " work units\n", mode ? "rn_callmethodat" : "rn_callmethod",
               s.ns, s.collections, s.extra, s.work);
    }
    return EXIT_SUCCESS;
}
