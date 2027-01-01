#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
#include "trace.h"
#include <string.h>

/* Only the two tested little-endian LP64 ABIs support direct entry. */
#if !defined(RN_NO_NATIVE_JIT) && defined(__LP64__) && \
    (defined(__APPLE__) || defined(__linux__)) && \
    (defined(__x86_64__) || defined(__AARCH64EL__) || defined(__arm64__)) && \
    !defined(__arm64e__) && (defined(__GNUC__) || defined(__clang__))
#include <sys/mman.h>
#include <unistd.h>
#define J_NATIVE 1
#endif

size_t j_page_size(void)
{
#ifdef J_NATIVE
    long page = sysconf(_SC_PAGESIZE);
    if (page >= J_CODE + 16) return (size_t)page;
#endif
    return 0;
}

bool j_native(JNative *out, const JTrace *trace)
{
    if (!out) return false;
    *out = (JNative){0};
#ifdef J_NATIVE
    if (!j_valid(trace)) return false;
    size_t size = j_page_size();
    if (!size) return false;
    uint8_t code[J_CODE];
#if defined(__x86_64__)
    size_t n = j_x64(trace, code);
#else
    size_t n = j_arm64(trace, code);
#endif
    if (!n || n > sizeof code) return false;
    /* Asking Linux only for WRITE also avoids READ_IMPLIES_EXEC while
     * staging code under a legacy process personality. */
#if defined(__linux__)
    const int staging = PROT_WRITE;
#else
    const int staging = PROT_READ | PROT_WRITE;
#endif
    void *page = mmap(NULL, size, staging,
                      MAP_PRIVATE | MAP_ANON, -1, 0);
    if (page == MAP_FAILED) return false;
    if (!page) {
        munmap(page, size);
        return false;
    }
    /* Leave zeroed bytes before the aligned entry point. Toolchains
     * with function type checks probe the prefix for a signature. */
    char *entry = (char *)page + 16;
    memcpy(entry, code, n);
    __builtin___clear_cache(entry, entry + n);
    if (mprotect(page, size, PROT_READ | PROT_EXEC) != 0) {
        munmap(page, size);
        return false;
    }
    /* Function and data pointers share a representation on these ABIs. */
    _Static_assert(sizeof out->entry == sizeof page, "incompatible code pointer");
    memcpy(&out->entry, &entry, sizeof entry);
    out->mem = page;
    out->size = size;
    return true;
#else
    (void)trace;
    return false;
#endif
}

void j_release(JNative *native)
{
#ifdef J_NATIVE
    if (native->mem) munmap(native->mem, native->size);
#endif
    *native = (JNative){0};
}
