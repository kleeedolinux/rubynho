#include "rubynho.h"
#include "options.h"
#include "source.h"
#include <inttypes.h>

#define SOURCE_LIMIT (4u * 1024u * 1024u)
#define BYTECODE_LIMIT (64u * 1024u * 1024u)

static void usage(rn_Config config)
{
    puts("Usage: rubynho [options] [-e CODE | FILE | -] [arguments...]\n"
         "       rubynho [options] --compile OUT.rnb [-e CODE | FILE | -]\n"
         "       rubynho [options] --bytecode IN.rnb [arguments...]\n"
         "Read source from stdin when FILE is omitted or '-'.\n"
         "Arguments after the program are available in ARGV.\n"
         "\n"
         "  -e CODE         Run an inline program\n"
         "  -c              Check source or bytecode without running\n"
         "  --compile OUT   Save v1 bytecode to a new file without running\n"
         "  --compile-compact OUT   Save compact v2 bytecode instead\n"
         "  --bytecode IN   Load trusted bytecode from a compatible build\n"
         "  --no-jit        Run only the bytecode interpreter\n"
         "  --jit           Enable portable JIT compilation\n"
         "  --native-jit    Allow native JIT where supported\n"
         "  --steps N       Limit VM work units\n"
         "  --memory N      Limit VM allocation in bytes\n"
         "  --output N      Limit program output in bytes\n"
         "  --depth N       Limit call depth\n"
         "  --gc-step N     Incremental collection work per VM safe point\n"
         "  --stats         Print VM statistics to stderr\n"
         "  -v, --version   Print version\n"
         "  -h, --help      Print this help");
    printf("\nDefault limits: %" PRIu64 " steps, %zu VM bytes, %zu output bytes, depth %u.\n"
           "Source is limited to 4 MiB and bytecode to 64 MiB.\n",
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
                    " gc_steps=%" PRIu64 " gc_max_step=%" PRIu64
                    " jit_compiles=%" PRIu64 " jit_entries=%" PRIu64 " jit_exits=%" PRIu64
                    " jit_native_entries=%" PRIu64
                    " cache_hits=%" PRIu64 " cache_misses=%" PRIu64
                    " shape_count=%" PRIu64 " shape_hits=%" PRIu64
                    " specialized_ops=%" PRIu64 " inlined_calls=%" PRIu64 "\n",
            s.instructions, s.memory_used, s.peak_memory, s.collections,
            s.gc_steps, s.gc_max_step,
            s.jit_compiles, s.jit_entries, s.jit_exits, s.jit_native_entries,
            s.cache_hits, s.cache_misses, s.shape_count, s.shape_hits, s.specialized_ops,
            s.inlined_calls);
}

typedef struct {
    FILE *file;
    size_t size;
    int error;
} Dump;

static bool write_bytecode(void *data, const void *bytes, size_t len)
{
    Dump *dump = data;
    if (len > BYTECODE_LIMIT - dump->size) {
        dump->error = EFBIG;
        return false;
    }
    errno = 0;
    if (len && fwrite(bytes, 1, len, dump->file) != len) {
        dump->error = errno ? errno : EIO;
        return false;
    }
    dump->size += len;
    return true;
}

static int save_bytecode(rn_State *L, const char *path, bool compact)
{
    /* C11 exclusive creation protects the source and any previous artifact. */
    Dump dump = {.file = fopen(path, "wbx")};
    if (!dump.file) {
        perror(path);
        return 1;
    }
    bool ok = rn_dumpx(L, -1, compact ? RN_BC_COMPACT : RN_BC_V1, write_bytecode, &dump);
    errno = 0;
    if (fclose(dump.file) != 0 && !dump.error) dump.error = errno ? errno : EIO;
    if (ok && !dump.error) return 0;
    fprintf(stderr, "%s: %s\n", path, dump.error ? strerror(dump.error) : rn_lasterror(L));
    if (remove(path) != 0) perror(path);
    return 1;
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
        size_t limit = opt->bytecode ? BYTECODE_LIMIT : SOURCE_LIMIT;
        buffer = read_input(input, limit, &len);
        if (!buffer) perror(name);
        if (opt->path) fclose(input);
        if (!buffer) return 1;
        source = buffer;
    }
    rn_Status status = opt->bytecode ? rn_loadbytecode(L, source, len)
                                    : rn_loadbuffer(L, source, len, name);
    free(buffer);
    if (status == RN_OK) {
        if (opt->compile_to) return save_bytecode(L, opt->compile_to, opt->compact);
        if (opt->check) puts(opt->bytecode ? "Bytecode OK" : "Syntax OK");
        else status = rn_pcall(L, 0);
    } else if (opt->bytecode) {
        fprintf(stderr, "%s: cannot load bytecode: %s\n", name, rn_lasterror(L));
        return 1;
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
        printf("Rubynho %s\n", rn_version());
        return 0;
    }
    if (opt.depth > config.call_limit) {
        fprintf(stderr, "rubynho: --depth exceeds the maximum of %u\n", config.call_limit);
        return 2;
    }

    config.write = write_stdout;
    if (opt.steps) config.instruction_limit = opt.steps;
    config.gc_step = opt.gc_step;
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
