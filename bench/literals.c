/* Isolate literal construction from parsing and dispatch. This benchmark
 * uses private VM interfaces. Build it against the matching source tree. */
#include "vm/vm.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { COUNT = 1000000, TRIALS = 21 };
typedef struct { double ms; size_t allocations, peak; uint64_t collections; } Sample;

static Sample measure(bool mixed, const rn_Config *config)
{
    rn_State *L = rn_newstate(config);
    if (!L) exit(EXIT_FAILURE);
    size_t idle = rn_stats(L).memory_used;
    Frame frame = {0};
    for (unsigned i = 0; i < 8; ++i) L->stack[i] = rn_int(42);
    clock_t start = clock();
    size_t fresh = 0;
    for (unsigned i = 0; i < COUNT; ++i) {
        unsigned n = mixed ? i % 9 : 2;
        L->top = n;
        L->stack[0] = rn_int(42);
        size_t before = rn_stats(L).memory_used;
        if (!rn_vm_literal(L, &frame, (Insn){.op = OP_ARRAY, .a = n}) ||
            L->top != 1 || L->stack[0].as.array->len != n) exit(EXIT_FAILURE);
        /* Each small literal occupies one cell. No collection can run
         * inside rn_vm_literal, so a new cell increases tracked memory. */
        fresh += rn_stats(L).memory_used > before;
        L->top = 0;
        if (L->stats.memory_used >= L->gc_threshold) rn_safepoint(L);
    }
    clock_t end = clock();
    if (start == (clock_t)-1 || end == (clock_t)-1 || end < start) exit(EXIT_FAILURE);
    rn_Stats stats = rn_stats(L);
    if (config->gc_step && (!stats.gc_steps || stats.gc_max_step > config->gc_step))
        exit(EXIT_FAILURE);
    rn_gc(L);
    if (rn_stats(L).memory_used != idle) exit(EXIT_FAILURE);
    rn_close(L);
    return (Sample){1000.0 * (end - start) / CLOCKS_PER_SEC, fresh,
                    stats.peak_memory, stats.collections};
}

static int compare(const void *a, const void *b)
{
    double x = ((const Sample *)a)->ms, y = ((const Sample *)b)->ms;
    return (x > y) - (x < y);
}

int main(int argc, char **argv)
{
    rn_Config config = rn_default_config();
    if (argc == 2 && !strcmp(argv[1], "--incremental")) config.gc_step = 32;
    else if (argc != 1) {
        fputs("usage: literals [--incremental]\n", stderr);
        return EXIT_FAILURE;
    }
    Sample rows[2][TRIALS];
    for (int i = 0; i < TRIALS; ++i) {
        int first = i % 2;
        rows[first][i] = measure(first != 0, &config);
        rows[1 - first][i] = measure(!first, &config);
    }
    printf("Median CPU trial of %d alternating pairs, %d array literals each, gc_step=%zu\n",
           TRIALS, COUNT, config.gc_step);
    for (int mode = 0; mode < 2; ++mode) {
        qsort(rows[mode], TRIALS, sizeof(Sample), compare);
        Sample s = rows[mode][TRIALS / 2];
        printf("%s %.2f ms, %zu new cells, %zu B peak, %" PRIu64 " collections\n",
               mode ? "widths 0-8" : "width 2", s.ms, s.allocations, s.peak, s.collections);
    }
    return EXIT_SUCCESS;
}
