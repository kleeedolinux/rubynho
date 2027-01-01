#ifndef RUBYNHO_CLI_OPTIONS_H
#define RUBYNHO_CLI_OPTIONS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    bool help, version, stats, check, bytecode, compact;
    int jit; /* -1 preserves the VM default. */
    const char *code, *path; /* Both NULL for stdin. */
    const char *compile_to;
    int first_arg;
    uint64_t steps;
    size_t memory, output, depth, gc_step;
} Options;

/* Zero means invalid. Reject signs, whitespace and overflow before conversion. */
static uintmax_t positive_decimal(const char *s, uintmax_t limit)
{
    uintmax_t value = 0;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9') return 0;
        unsigned digit = (unsigned)(*s - '0');
        if (value > (limit - digit) / 10) return 0;
        value = value * 10 + digit;
    }
    return value;
}

static int parse_options(Options *opt, int argc, char **argv)
{
    *opt = (Options){.jit = -1, .first_arg = argc};
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0)
            opt->help = true;
        else if (strcmp(arg, "-v") == 0 || strcmp(arg, "--version") == 0)
            opt->version = true;
        else if (strcmp(arg, "--stats") == 0) opt->stats = true;
        else if (strcmp(arg, "-c") == 0) opt->check = true;
        else if (strcmp(arg, "--jit") == 0) opt->jit = 1;
        else if (strcmp(arg, "--no-jit") == 0) opt->jit = 0;
        else if (strcmp(arg, "--native-jit") == 0) opt->jit = 2;
        else if (strcmp(arg, "--steps") == 0 || strcmp(arg, "--memory") == 0 ||
                 strcmp(arg, "--gc-step") == 0 ||
                 strcmp(arg, "--output") == 0 || strcmp(arg, "--depth") == 0) {
            bool steps = strcmp(arg, "--steps") == 0;
            uintmax_t limit = steps ? UINT64_MAX : SIZE_MAX;
            uintmax_t n = ++i < argc ? positive_decimal(argv[i], limit) : 0;
            if (!n) {
                fprintf(stderr, "rubynho: %s requires a positive decimal integer in range\n", arg);
                return 0;
            }
            if (steps) opt->steps = (uint64_t)n;
            else if (strcmp(arg, "--output") == 0) opt->output = (size_t)n;
            else if (strcmp(arg, "--depth") == 0) opt->depth = (size_t)n;
            else if (strcmp(arg, "--gc-step") == 0) opt->gc_step = (size_t)n;
            else opt->memory = (size_t)n;
        } else if (strcmp(arg, "--compile") == 0 || strcmp(arg, "--compile-compact") == 0 ||
                   strcmp(arg, "--bytecode") == 0) {
            if (opt->compile_to) {
                fputs("rubynho: specify only one bytecode mode\n", stderr);
                return 0;
            }
            if (++i == argc || !argv[i][0] || argv[i][0] == '-') {
                fprintf(stderr, "rubynho: %s requires a file path\n", arg);
                return 0;
            }
            if (strcmp(arg, "--bytecode") == 0) {
                opt->bytecode = true;
                opt->path = argv[i];
                opt->first_arg = i + 1;
                break;
            }
            opt->compile_to = argv[i];
            opt->compact = strcmp(arg, "--compile-compact") == 0;
        } else if (strcmp(arg, "-e") == 0) {
            if (++i == argc) {
                fputs("rubynho: -e requires code\n", stderr);
                return 0;
            }
            opt->code = argv[i++];
            if (i < argc && strcmp(argv[i], "--") == 0) ++i;
            opt->first_arg = i;
            break;
        } else {
            if (strcmp(arg, "--") == 0) {
                if (++i == argc) break;
                arg = argv[i];
            } else if (arg[0] == '-' && arg[1]) {
                fprintf(stderr, "rubynho: unknown option %s\n", arg);
                return 0;
            }
            if (strcmp(arg, "-") != 0) opt->path = arg;
            opt->first_arg = i + 1;
            break;
        }
    }
    if (opt->compile_to && (opt->check || opt->first_arg != argc)) {
        fputs("rubynho: --compile takes source only, without -c or program arguments\n", stderr);
        return 0;
    }
    return 1;
}

#endif
