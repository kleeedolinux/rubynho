/* Whole-process benchmark. Validate stdout on the warmup and every trial. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { MAX_TRIALS = 1000 };

/* Accept a single line, with or without a final LF. Drain even on mismatch
   so the child can finish and its exit status is meaningful. */
static int matches(int fd, const char *expected)
{
    char buf[4096];
    int newline = 0, valid = 1;
    for (;;) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            perror("read");
            return 0;
        }
        if (n == 0) return valid && !*expected;
        for (ssize_t i = 0; valid && i < n; ++i) {
            if (*expected) valid = buf[i] == *expected++;
            else if (!newline && buf[i] == '\n') newline = 1;
            else valid = 0;
        }
    }
}

static double trial(char **command, const char *expected)
{
    int fds[2], status;
    struct timespec start, finish;
    if (pipe(fds) || clock_gettime(CLOCK_MONOTONIC, &start)) {
        perror("benchmark setup");
        exit(1);
    }
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        exit(1);
    }
    if (pid == 0) {
        close(fds[0]);
        if (fds[1] != STDOUT_FILENO) {
            if (dup2(fds[1], STDOUT_FILENO) < 0) _exit(126);
            close(fds[1]);
        }
        execvp(command[0], command);
        perror(command[0]);
        _exit(127);
    }
    close(fds[1]);
    int valid = matches(fds[0], expected);
    close(fds[0]);
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        perror("waitpid");
        exit(1);
    }
    if (clock_gettime(CLOCK_MONOTONIC, &finish)) {
        perror("clock_gettime");
        exit(1);
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "%s failed during benchmark\n", command[0]);
        exit(1);
    }
    if (!valid) {
        fprintf(stderr, "%s produced unexpected output, expected '%s'\n",
                command[0], expected);
        exit(1);
    }
    return (double)(finish.tv_sec - start.tv_sec) * 1000.0
         + (double)(finish.tv_nsec - start.tv_nsec) / 1000000.0;
}

static int compare(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double median(double *samples, long count)
{
    qsort(samples, (size_t)count, sizeof *samples, compare);
    return (samples[(count - 1) / 2] + samples[count / 2]) / 2.0;
}

int main(int argc, char **argv)
{
    int pair = argc > 1 && !strcmp(argv[1], "--pair");
    if (pair) {
        ++argv;
        --argc;
    }
    char *end = NULL;
    long count = argc >= 4 + pair ? strtol(argv[1], &end, 10) : 0;
    if (count < 1 || count > MAX_TRIALS || *end || strchr(argv[2], '\n')) {
        fprintf(stderr, "usage: time [--pair] REPEATS(1-%d) EXPECTED [BASELINE] EXECUTABLE [ARGS...]\n",
                MAX_TRIALS);
        return 2;
    }

    double samples[MAX_TRIALS];
    if (pair) {
        /* Alternate which binary runs first so changing system load is
         * less likely to favor either build. Both get identical arguments. */
        char *binary[2] = {argv[3], argv[4]};
        double other[MAX_TRIALS];
        double *times[2] = {samples, other};
        for (long i = 0; i <= count; ++i) {
            for (int j = 0; j < 2; ++j) {
                int which = (int)(i % 2) ^ j;
                argv[4] = binary[which];
                double ms = trial(argv + 4, argv[2]);
                if (i) times[which][i - 1] = ms;
            }
        }
        printf("%12.2f%12.2f\n", median(samples, count), median(other, count));
        return fflush(stdout) == EOF;
    }
    trial(argv + 3, argv[2]);
    for (long i = 0; i < count; ++i) samples[i] = trial(argv + 3, argv[2]);
    printf("%.2f\n", median(samples, count));
    return fflush(stdout) == EOF;
}
