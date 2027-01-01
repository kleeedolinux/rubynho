#ifndef RN_OBJECT_CACHE_H
#define RN_OBJECT_CACHE_H
#include "internal.h"

/* Probe adjacent pairs only on collisions. Entries disappear together
 * on invalidation, so the first unfilled pair terminates a search. */
enum { RN_SITE_PROBES = 4 };

/* A conditional return covers only part of the method. The loop compiler
 * cannot lower the unchecked remainder as a straight-line leaf. */
enum { RN_CONDITIONAL = 128 };

static inline CallSite *rn_site_pair(rn_State *L, const Function *fn, size_t pc)
{
    enum { count = sizeof L->sites / sizeof *L->sites };
    _Static_assert(count >= 2 * RN_SITE_PROBES && count % 2 == 0, "expected pairs of call sites");
    size_t mix = pc ^ (pc >> 3) ^ fn->count;
    return &L->sites[2 * (mix % (count / 2))];
}

static inline CallSite *rn_site_next(rn_State *L, CallSite *pair)
{
    pair += 2;
    return pair == L->sites + sizeof L->sites / sizeof *pair ? L->sites : pair;
}

#if !defined(__OPTIMIZE_SIZE__) && (defined(__GNUC__) || defined(__clang__))
__attribute__((always_inline))
#endif
static inline const CallSite *rn_site_lookup(rn_State *L, const Function *fn,
                                             size_t pc, const Class *klass,
                                             const String *name)
{
    CallSite *pair = rn_site_pair(L, fn, pc);
    for (unsigned probe = 0; probe < RN_SITE_PROBES; ++probe) {
        for (size_t i = 0; i < 2; ++i) {
            const CallSite *site = &pair[i];
            if (site->fn == fn && site->pc == pc &&
                site->entry.klass == klass && site->entry.name == name)
                return site;
        }
        if (!pair[1].fn) break;
        pair = rn_site_next(L, pair);
    }
    return NULL;
}

void rn_site_fill(rn_State *L, const Function *fn, size_t pc,
                  const Class *klass, const String *name);

/* A cached miss represents an unmetered method lookup. Both engines must
 * respect host overrides, ancestor changes and the call-depth limit before
 * skipping a send. The caller checks that recv is an Array. */
static inline bool rn_builtin_index(rn_State *L, Value key, bool store)
{
    if (key.type != RN_SYMBOL || !key.as.str || !key.as.str->frozen ||
        L->depth >= L->config.call_limit) return false;
    const String *name = key.as.str;
    size_t count = sizeof L->dispatch / sizeof *L->dispatch;
    const DispatchEntry *cache = &L->dispatch[name->hash % count];
    return cache->name == name && cache->klass == L->classes[RN_ARRAY] &&
           !cache->owner && rn_name_is(name, store ? "[]=" : "[]") &&
           (!L->natives->len || rn_table_get(L->natives, name).type != RN_NATIVE);
}
#endif
