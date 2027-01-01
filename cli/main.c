#include "rubynho.h"
#include "options.h"
#include "source.h"
#include <inttypes.h>

static void usage(rn_Config config)
{
    puts("Usage: rubynho [options] [-e CODE | FILE | -] [arguments...]\n"
         "Read source from stdin when FILE is omitted or '-'.\n"
         "Arguments after the program are available in ARGV.\n"
         "\n"
         "  -e CODE         Run an inline program\n"
         "  -c              Check syntax without running\n"
         "  --no-jit        Run only the bytecode interpreter\n"
         "  --jit           Enable portable JIT compilation\n"
         "  --native-jit    Allow native JIT where supported\n"
         "  --steps N       Limit VM work units\n"
         "  --memory N      Limit VM allocation in bytes\n"
         "  --output N      Limit program output in bytes\n"
         "  --depth N       Limit call depth\n"
         "  --stats         Print VM statistics to stderr\n"
         "  -v, --version   Print version\n"
         "  -h, --help      Print this help");
    printf("\nDefault limits: %" PRIu64 " steps, %zu VM bytes, %zu output bytes, depth %u.\n"
           "Input files and stdin are limited to 4 MiB.\n",
           config.instruction_limit, config.memory_limit, config.output_limit, config.call_limit);
}

static void write_stdout(void *data, const char *bytes, size_t length)
{
    (void)data;
    if (length) fwrite(bytes, 1, length, stdout);
}

static bool set_arguments(rn_State *L, int count, char **args)
{
    if (!rn_newarray(L)) return false;
    for (int i = 0; i < count; ++i) {
        if (!rn_pushstring(L, args[i]) || !rn_seti(L, -2, i)) return false;
    }
    return rn_setglobal(L, "ARGV");
}

static void show_stats(rn_Stats s)
{
    fprintf(stderr, "rubynho: instructions=%" PRIu64 " memory=%zu peak=%zu gc=%zu"
                    " jit_compiles=%" PRIu64 " jit_entries=%" PRIu64 " jit_exits=%" PRIu64
                    " jit_native_entries=%" PRIu64 "\n",
            s.instructions, s.memory_used, s.peak_memory, s.collections,
            s.jit_compiles, s.jit_entries, s.jit_exits, s.jit_native_entries);
}

static int run(rn_State *L, const Options *opt)
{
    const char *name = opt->code ? "-e" : opt->path ? opt->path : "<stdin>";
    const char *source = opt->code;
    char *buffer = NULL;
    size_t len;
    if (source) {
        len = strlen(source);
    } else {
        FILE *input = opt->path ? fopen(opt->path, "rb") : stdin;
        if (!input) {
            perror(name);
            return 1;
        }
        buffer = read_source(input, 4u * 1024u * 1024u, &len);
        if (!buffer) perror(name);
        if (opt->path) fclose(input);
        if (!buffer) return 1;
        source = buffer;
    }
    rn_Status status = rn_loadbuffer(L, source, len, name);
    free(buffer);
    if (status == RN_OK) {
        if (opt->check) puts("Syntax OK");
        else status = rn_pcall(L, 0);
    }
    if (status != RN_OK) {
        if (status == RN_SYNTAX) fputs("SyntaxError: ", stderr);
        fprintf(stderr, "%s\n", rn_lasterror(L));
    }
    if (fflush(stdout) == EOF || ferror(stdout)) {
        fputs("rubynho: failed to write stdout\n", stderr);
        return 1;
    }
    return status == RN_OK ? 0 : 1;
}

int main(int argc, char **argv)
{
    Options opt;
    if (!parse_options(&opt, argc, argv)) return 2;
    rn_Config config = rn_default_config();
    if (opt.help) {
        usage(config);
        return 0;
    }
    if (opt.version) {
        puts("Rubynho " RN_VERSION);
        return 0;
    }
    if (opt.depth > config.call_limit) {
        fprintf(stderr, "rubynho: --depth exceeds the maximum of %u\n", config.call_limit);
        return 2;
    }

    config.write = write_stdout;
    if (opt.steps) config.instruction_limit = opt.steps;
    if (opt.memory) config.memory_limit = opt.memory;
    if (opt.output) config.output_limit = opt.output;
    if (opt.depth) config.call_limit = (unsigned)opt.depth;
    if (opt.jit >= 0) {
        config.jit = opt.jit != 0;
        config.native_jit = opt.jit == 2;
    }

    rn_State *L = rn_newstate(&config);
    if (!L) {
        fputs("rubynho: cannot initialize VM, check memory limit\n", stderr);
        return 1;
    }
    int result = 1;
    if (set_arguments(L, argc - opt.first_arg, argv + opt.first_arg)) result = run(L, &opt);
    else fprintf(stderr, "rubynho: cannot set ARGV: %s\n", rn_lasterror(L));
    if (opt.stats) show_stats(rn_stats(L));
    rn_close(L);
    return result;
}
