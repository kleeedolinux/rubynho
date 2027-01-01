#define _GNU_SOURCE 1
#define _DARWIN_C_SOURCE 1
#include "../cli/worker_policy.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>

static void check_cap(int resource, rlim_t expected)
{
    struct rlimit limit;
    assert(getrlimit(resource, &limit) == 0);
    assert(limit.rlim_cur <= expected && limit.rlim_max == limit.rlim_cur);
}

int main(void)
{
    int extra = dup(STDIN_FILENO);
    assert(extra > STDERR_FILENO);
    assert(close_extra_fds());
    assert(fcntl(extra, F_GETFD) == -1 && errno == EBADF);
    assert(worker_limits());
    check_cap(RLIMIT_NOFILE, 3);
    check_cap(RLIMIT_CORE, 0);
    check_cap(RLIMIT_CPU, 1);
#ifdef __linux__
    check_cap(RLIMIT_AS, 128u * 1024u * 1024u);
    assert(restrict_syscalls());
    assert(open("/dev/null", O_RDONLY) == -1 && errno == EPERM);
    assert(write(STDIN_FILENO, "", 0) == -1 && errno == EPERM);
    char byte;
    assert(read(STDOUT_FILENO, &byte, 0) == -1 && errno == EPERM);
    assert(write(STDOUT_FILENO, "", 0) == 0);
    int flags = MAP_ANONYMOUS | MAP_PRIVATE;
    void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, flags, -1, 0);
    assert(p != MAP_FAILED);
    assert(mprotect(p, 4096, PROT_EXEC) == -1 && errno == EPERM);
    assert(munmap(p, 4096) == 0);
    assert(mmap(NULL, 4096, PROT_EXEC, flags, -1, 0) == MAP_FAILED && errno == EPERM);
#endif
    _exit(0);
}
