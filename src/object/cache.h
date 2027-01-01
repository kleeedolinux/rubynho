#ifndef RN_OBJECT_CACHE_H
#define RN_OBJECT_CACHE_H
#include "internal.h"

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
