#ifndef RUBYNHO_WORKER_POLICY_H
#define RUBYNHO_WORKER_POLICY_H

#include <errno.h>
#include <stdbool.h>
#include <sys/resource.h>
#include <unistd.h>

#if defined(__linux__)
#include <limits.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>

/* Only these two little-endian ABIs are tested by this filter. Do not
 * silently run an unfiltered Linux child on an unknown architecture. */
#if defined(__x86_64__) && !defined(__ILP32__)
#define WORKER_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__) && defined(__AARCH64EL__)
#define WORKER_ARCH AUDIT_ARCH_AARCH64
#else
#error "rubynho-worker requires Linux x86-64 or little-endian AArch64"
#endif

static bool close_extra_fds(void)
{
    return syscall(SYS_close_range, 3u, UINT_MAX, 0) == 0;
}

/* Install before reading any guest input. No pathname, socket, process,
 * executable mapping or arbitrary descriptor operations are permitted. */
static bool restrict_syscalls(void)
{
#define ALLOW BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
#define DENY BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM)
#define IS(n, skip) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (n), 0, (skip))
#define PERMIT(name) IS(SYS_##name, 1), ALLOW
#define ARG(index) BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[index]))
    struct sock_filter rules[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, WORKER_ARCH, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        PERMIT(exit), PERMIT(exit_group), PERMIT(rt_sigreturn),
        PERMIT(brk), PERMIT(munmap), PERMIT(mremap), PERMIT(madvise),
        PERMIT(futex), PERMIT(clock_gettime),
        IS(SYS_read, 4), ARG(0), IS(STDIN_FILENO, 1), ALLOW, DENY,
        IS(SYS_write, 6), ARG(0), IS(STDOUT_FILENO, 1), ALLOW,
        IS(STDERR_FILENO, 1), ALLOW, DENY,
        IS(SYS_mprotect, 4), ARG(2),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, PROT_EXEC, 0, 1), DENY, ALLOW,
        IS(SYS_mmap, 6), ARG(2),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, PROT_EXEC, 0, 1), DENY,
        ARG(3), BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, MAP_ANONYMOUS, 0, 1), ALLOW,
        DENY
    };
#undef ALLOW
#undef DENY
#undef IS
#undef PERMIT
#undef ARG
    struct sock_fprog program = {
        .len = (unsigned short)(sizeof rules / sizeof *rules), .filter = rules
    };
    return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
           prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0;
}
#elif defined(__APPLE__)
#include <libproc.h>

/* Count open descriptors, including ones above a lowered soft limit. This
 * single-threaded executable never opens new descriptors during cleanup. */
static bool close_extra_fds(void)
{
    struct proc_fdinfo files[128];
    for (;;) {
        int size = proc_pidinfo(getpid(), PROC_PIDLISTFDS, 0, files, sizeof files);
        if (size <= 0 || (size_t)size > sizeof files ||
            (size_t)size % sizeof *files) return false;
        size_t count = (size_t)size / sizeof *files;
        for (size_t i = 0; i < count; i++)
            if (files[i].proc_fd > STDERR_FILENO && close(files[i].proc_fd) != 0)
                return false;
        if ((size_t)size < sizeof files) return true;
    }
}
#else
#error "rubynho-worker currently supports Linux and macOS"
#endif

/* Never increase an inherited soft or hard limit. */
static bool cap_resource(int resource, rlim_t cap)
{
    struct rlimit limit;
    if (getrlimit(resource, &limit) != 0) return false;
    if (limit.rlim_cur > cap) limit.rlim_cur = cap;
    limit.rlim_max = limit.rlim_cur;
    return setrlimit(resource, &limit) == 0;
}

static bool worker_limits(void)
{
    if (!cap_resource(RLIMIT_CORE, 0) || !cap_resource(RLIMIT_CPU, 1) ||
        !cap_resource(RLIMIT_NOFILE, 3)) return false;
#ifdef __linux__
    if (!cap_resource(RLIMIT_AS, 128u * 1024u * 1024u)) return false;
#endif
    return true;
}
#endif
