#ifndef RN_OBJECT_CACHE_H
#define RN_OBJECT_CACHE_H
#include "internal.h"

/* Two ways retain both classes at an alternating call site. The index
 * only picks a pair. Full guards distinguish callers and instructions
 * even when functions share the same code size or the same symbol. */
static inline CallSite *rn_site_pair(rn_State *L, const Function *fn, size_t pc)
{
    enum { count = sizeof L->sites / sizeof *L->sites };
    _Static_assert(count >= 2 && count % 2 == 0, "expected pairs of call sites");
    size_t mix = pc ^ (pc >> 3) ^ fn->count;
    return &L->sites[2 * (mix % (count / 2))];
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((always_inline))
#endif
static inline const DispatchEntry *rn_site_lookup(const CallSite *pair,
                                                  const Function *fn, size_t pc,
                                                  const Class *klass, const String *name)
{
    for (size_t i = 0; i < 2; ++i) {
        const CallSite *site = &pair[i];
        if (site->fn == fn && site->pc == pc &&
            site->entry.klass == klass && site->entry.name == name)
            return &site->entry;
    }
    return NULL;
}

/* Copy only a current, unmetered Ruby method resolution. The name cache
 * never publishes lookups that spent budget on long names or ancestry.
 * Calls may collect, edit methods or recurse, so recheck both tables
 * before publishing a cold resolution. Never retain a result value. */
static inline void rn_site_fill(rn_State *L, const Function *fn, size_t pc,
                                const Class *klass, const String *name)
{
    size_t count = sizeof L->dispatch / sizeof *L->dispatch;
    const DispatchEntry *entry = &L->dispatch[name->hash % count];
    if (entry->klass != klass || entry->name != name || !entry->owner ||
        entry->method.type != RN_FUNCTION || !entry->method.as.fn) return;
    CallSite *pair = rn_site_pair(L, fn, pc);
    if (rn_site_lookup(pair, fn, pc, klass, name)) return;
    pair[1] = pair[0];
    pair[0] = (CallSite){fn, pc, *entry};
}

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
