/* Optional comparison driver. Only this executable links the reference VM.
 * Give both engines the same expression and check its integer result after
 * the timer stops. Each trial uses a newly compiled program in a fresh VM. */
#include "rubynho.h"
#include <mruby.h>
#include <mruby/compile.h>
#include <mruby/proc.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { TRIALS = 21 };

static void fail(const char *what)
{
    fprintf(stderr, "paired benchmark failed during %s\n", what);
    exit(EXIT_FAILURE);
}

static double us(clock_t start, clock_t end)
{
    if (start == (clock_t)-1 || end == (clock_t)-1 || end < start) fail("timing");
    return (end - start) * 1e6 / CLOCKS_PER_SEC;
}

static double reference(const char *source, size_t len, int64_t expected)
{
    mrb_state *m = mrb_open();
    if (!m) fail("mrb_open");
    mrb_ccontext *c = mrb_ccontext_new(m);
    if (!c) fail("mrb_ccontext_new");
    c->no_exec = 1;
    mrb_value code = mrb_load_nstring_cxt(m, source, len, c);
    if (m->exc || !mrb_proc_p(code)) fail("mruby compilation");
    mrb_value self = mrb_top_self(m);
    const struct RProc *program = mrb_proc_ptr(code);
    clock_t start = clock();
    mrb_value result = mrb_top_run(m, program, self, 0);
    clock_t end = clock();
    if (m->exc || !mrb_integer_p(result) || mrb_integer(result) != expected)
        fail("mruby result check");
    mrb_ccontext_free(m, c);
    mrb_close(m);
    return us(start, end);
}

static double rubynho(const char *source, size_t len, int64_t expected)
{
    rn_State *L = rn_open();
    if (!L || rn_loadbuffer(L, source, len, "bench") != RN_OK) fail("Rubynho compilation");
    clock_t start = clock();
    rn_Status status = rn_pcall(L, 0);
    clock_t end = clock();
    if (status != RN_OK || rn_gettop(L) != 1 ||
        !rn_isinteger(L, 1) || rn_tointeger(L, 1) != expected) fail("Rubynho result check");
    rn_close(L);
    return us(start, end);
}

static int compare(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

int main(int argc, char **argv)
{
    if (argc != 3) fail("arguments");
    errno = 0;
    char *end;
    intmax_t expected = strtoimax(argv[2], &end, 10);
    if (errno || end == argv[2] || *end || expected < INT64_MIN || expected > INT64_MAX)
        fail("expected integer");
    char source[4096];
    size_t len = fread(source, 1, sizeof source, stdin);
    if (!len || fgetc(stdin) != EOF || ferror(stdin)) fail("reading script");

    /* Keep the final expression, omitting only its output wrapper. */
    while (len && (source[len-1] == '\n' || source[len-1] == '\r')) --len;
    size_t last = len;
    while (last && source[last - 1] != '\n') --last;
    if (len - last <= 5 || memcmp(source + last, "puts ", 5)) fail("final puts");
    len -= 5;
    memmove(source + last, source + last + 5, len - last);
    source[len] = '\0';

    double samples[2][TRIALS];
    for (unsigned i = 0; i <= TRIALS; ++i) {
        for (unsigned j = 0; j < 2; ++j) {
            unsigned k = (i + j) % 2;
            double elapsed = k ? rubynho(source, len, expected) : reference(source, len, expected);
            if (i) samples[k][i - 1] = elapsed;
        }
    }
    for (unsigned k = 0; k < 2; ++k) qsort(samples[k], TRIALS, sizeof(double), compare);
    printf("%-14s%14.0f%14.0f\n", argv[1], samples[0][TRIALS / 2], samples[1][TRIALS / 2]);
    return EXIT_SUCCESS;
}
