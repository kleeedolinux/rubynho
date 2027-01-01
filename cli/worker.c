/* Standalone, single-threaded supervisor. Never fork an embedding application
 * containing secrets, open capabilities or live threads to run guest code. */
#define _GNU_SOURCE 1
#define _DARWIN_C_SOURCE 1
#include "rubynho.h"
#include "worker_policy.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>

#ifndef RN_NO_NATIVE_JIT
#error "Build the worker and its library with RN_NO_NATIVE_JIT"
#endif

enum {
    MAX_SOURCE = 1024 * 1024, MAX_OUTPUT = 256 * 1024,
    SCRIPT_ERROR = 1, BAD_OPTIONS = 2, QUOTA = 3, TIMEOUT = 124, HOST_ERROR = 125
};

static bool send_bytes(int fd, const char *data, size_t len)
{
    while (len) {
        ssize_t n = write(fd, data, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        data += n;
        len -= (size_t)n;
    }
    return true;
}

static void output(void *context, const char *bytes, size_t size)
{
    size_t *left = context;
    if (size > *left || !send_bytes(STDOUT_FILENO, bytes, size)) _exit(HOST_ERROR);
    *left -= size;
}

static int report(int status, const char *message)
{
    /* VM diagnostics may contain guest-controlled bytes. */
    return send_bytes(STDERR_FILENO, message, strlen(message)) ? status : HOST_ERROR;
}

static int evaluate(void)
{
    char *source = malloc(MAX_SOURCE + 1);
    if (!source) return HOST_ERROR;
    size_t length = 0;
    for (;;) {
        ssize_t n = read(STDIN_FILENO, source + length, MAX_SOURCE + 1 - length);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { free(source); return HOST_ERROR; }
        if (!n) break;
        length += (size_t)n;
        if (length > MAX_SOURCE) {
            free(source);
            return report(QUOTA, "source limit exceeded\n");
        }
    }
    source[length] = '\0';
    rn_Config config = rn_default_config();
    size_t left = MAX_OUTPUT;
    config.output_limit = left;
    config.write = output;
    config.write_data = &left;
    config.native_jit = false;
    config.instruction_limit = 10000000;
    config.call_limit = 64;
    rn_State *L = rn_newstate(&config);
    if (!L) { free(source); return HOST_ERROR; }
    rn_Status status = rn_loadbuffer(L, source, length, "<worker>");
    free(source);
    if (status == RN_OK) status = rn_pcall(L, 0);
    rn_close(L);
    if (status == RN_OK) return 0;
    if (status == RN_LIMIT || status == RN_MEMORY)
        return report(QUOTA, "resource limit exceeded\n");
    return report(SCRIPT_ERROR, status == RN_SYNTAX ? "syntax error\n" : "script error\n");
}

static int child(pid_t parent, unsigned ms)
{
#ifdef __linux__
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || getppid() != parent) return HOST_ERROR;
#else
    (void)parent;
#endif
    /* Backstop a blocked read even if the supervisor dies unexpectedly. */
    alarm(ms / 1000 + 2);
    if (!worker_limits()) return HOST_ERROR;
#ifdef __linux__
    if (!restrict_syscalls()) return HOST_ERROR;
#endif
    return evaluate();
}

static int supervise(pid_t pid, struct timespec start, unsigned ms)
{
    int status, failure = HOST_ERROR;
    for (;;) {
        struct timespec now;
        if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) break;
        int64_t seconds = now.tv_sec - start.tv_sec;
        if (seconds > 10 || seconds * INT64_C(1000000000) +
            now.tv_nsec - start.tv_nsec >= ms * INT64_C(1000000)) {
            failure = TIMEOUT;
            break;
        }
        pid_t result = waitpid(pid, &status, WNOHANG);
        if (result == pid)
            return WIFEXITED(status) ? WEXITSTATUS(status) : HOST_ERROR;
        if (result < 0 && errno != EINTR) {
            if (errno == ECHILD) return HOST_ERROR;
            break;
        }
        struct timespec tick = {0, 1000000};
        if (nanosleep(&tick, NULL) && errno != EINTR) break;
    }
    /* SIGCHLD has its default disposition. The child's PID cannot be
     * recycled before our waitpid, even if it just finished on its own. */
    if (kill(pid, SIGKILL) != 0 && errno != ESRCH) return HOST_ERROR;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return HOST_ERROR;
    return failure;
}

static unsigned timeout_ms(int argc, char **argv)
{
    if (argc == 1) return 2000;
    if (argc != 3 || strcmp(argv[1], "--timeout-ms")) return 0;
    unsigned n = 0;
    for (const char *s = argv[2]; *s; ++s) {
        if (*s < '0' || *s > '9') return 0;
        n = n * 10 + (unsigned)(*s - '0');
        if (n > 10000) return 0;
    }
    return n;
}

int main(int argc, char **argv)
{
    unsigned ms = timeout_ms(argc, argv);
    if (!ms) {
        fputs("Usage: rubynho-worker [--timeout-ms 1..10000] < script.rb\n", stderr);
        return BAD_OPTIONS;
    }

    sigset_t empty;
    struct timespec start;
    if (sigemptyset(&empty) || sigprocmask(SIG_SETMASK, &empty, NULL) ||
        signal(SIGCHLD, SIG_DFL) == SIG_ERR || signal(SIGALRM, SIG_DFL) == SIG_ERR ||
        signal(SIGPIPE, SIG_IGN) == SIG_ERR || !close_extra_fds() ||
        clock_gettime(CLOCK_MONOTONIC, &start) != 0) return HOST_ERROR;

    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0) return HOST_ERROR;
    if (!pid) _exit(child(parent, ms));
    return supervise(pid, start, ms);
}
