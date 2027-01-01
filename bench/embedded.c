/* Time one protected call in an initialized state. Each sample starts
 * with a fresh compilation so Ruby definitions and caches cannot leak. */
#include "rubynho.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { TRIALS = 21 };
typedef struct { char bytes[64]; size_t used; } Output;

static void capture(void *context, const char *data, size_t length)
{
    Output *o = context;
    if (length > sizeof o->bytes - o->used) exit(EXIT_FAILURE);
    if (length) memcpy(o->bytes + o->used, data, length);
    o->used += length;
}

static int compare(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

int main(int argc, char **argv)
{
    if (argc != 3) return EXIT_FAILURE;
    char source[4096];
    size_t len = fread(source, 1, sizeof source, stdin);
    if (!len || fgetc(stdin) != EOF || ferror(stdin)) return EXIT_FAILURE;
    size_t expected = strlen(argv[2]);
    double us[TRIALS];
    uint64_t work = 0, entries = 0;
    for (int i = -1; i < TRIALS; ++i) {
        Output out = {0};
        rn_Config cfg = rn_default_config();
        cfg.write = capture;
        cfg.write_data = &out;
        rn_State *L = rn_newstate(&cfg);
        if (!L) return EXIT_FAILURE;
        if (rn_loadbuffer(L, source, len, argv[1]) != RN_OK) {
            fprintf(stderr, "%s: %s\n", argv[1], rn_lasterror(L));
            rn_close(L);
            return EXIT_FAILURE;
        }
        rn_Stats before = rn_stats(L);
        clock_t start = clock();
        rn_Status status = rn_pcall(L, 0);
        clock_t end = clock();
        rn_Stats after = rn_stats(L);
        uint64_t units = after.instructions - before.instructions;
        uint64_t jit = after.jit_entries - before.jit_entries;
        if (status != RN_OK || rn_gettop(L) != 1 || out.used != expected + 1 ||
            out.bytes[expected] != '\n' || memcmp(out.bytes, argv[2], expected) ||
            (i >= 0 && (work != units || entries != jit)) ||
            start == (clock_t)-1 || end == (clock_t)-1 || end < start) {
            fprintf(stderr, "%s: invalid trial %d (%s)\n", argv[1], i, rn_lasterror(L));
            rn_close(L);
            return EXIT_FAILURE;
        }
        work = units;
        entries = jit;
        if (i >= 0) us[i] = (end - start) * 1e6 / CLOCKS_PER_SEC;
        rn_close(L);
    }
    qsort(us, TRIALS, sizeof *us, compare);
    printf("%-14s%12.2f%16" PRIu64 "%14" PRIu64 "\n", argv[1],
           us[TRIALS / 2], work, entries);
    return EXIT_SUCCESS;
}
