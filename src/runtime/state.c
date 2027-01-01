#include "internal.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

void rn_destroy_heap(rn_State *L);

const char *rn_version(void)
{
    return RN_VERSION;
}

rn_Config rn_default_config(void)
{
    return (rn_Config){
        .memory_limit = 16u * 1024u * 1024u,
        .instruction_limit = UINT64_C(100000000),
        .output_limit = 1024u * 1024u,
        .call_limit = RN_MAX_DEPTH,
        .jit = true
    };
}

rn_State *rn_newstate(const rn_Config *config)
{
    rn_Config options = config ? *config : rn_default_config();
    rn_Config defaults = rn_default_config();
    if (!options.memory_limit) options.memory_limit = defaults.memory_limit;
    if (!options.instruction_limit) options.instruction_limit = defaults.instruction_limit;
    if (!options.output_limit) options.output_limit = defaults.output_limit;
    if (!options.call_limit || options.call_limit > RN_MAX_DEPTH)
        options.call_limit = RN_MAX_DEPTH;
    if (options.memory_limit < sizeof(rn_State)) return NULL;
    rn_State *L = calloc(1, sizeof *L);
    if (!L) return NULL;
    atomic_init(&L->interrupted, false);
    L->config = options;
    L->initializing = true;
    L->stats.peak_memory = L->stats.memory_used = sizeof *L;
    L->remaining = options.instruction_limit;
    L->stack = rn_resize(L, NULL, 0, sizeof(Value) * RN_STACK_MAX);
    if (!L->stack || !(L->globals = rn_hash(L)) || !(L->constants = rn_hash(L)) ||
        !(L->natives = rn_hash(L)) || !rn_init_classes(L) || L->status != RN_OK) {
        rn_close(L);
        return NULL;
    }
    L->initializing = false;
    rn_gc(L);
    L->stats.collections = 0;
    return L;
}

rn_State *rn_open(void) { return rn_newstate(NULL); }

void rn_close(rn_State *L)
{
    if (!L || L->busy || L->frame || L->depth || L->finalizing || L->writing) return;
    rn_destroy_heap(L);
    rn_free_usermethods(L);
    rn_shapes_free(L);
    free(L->stack);
    free(L);
}

rn_Stats rn_stats(const rn_State *L) { return L ? L->stats : (rn_Stats){0}; }
void rn_setjit(rn_State *L, bool enabled) { if (L && !L->finalizing) L->config.jit = enabled; }
rn_Status rn_status(const rn_State *L) { return L ? L->status : RN_API; }
const char *rn_lasterror(const rn_State *L) { return L ? L->error : "null state"; }

void rn_clearerror(rn_State *L)
{
    if (!L || L->finalizing) return;
    if ((L->busy || L->frame) && (L->status == RN_LIMIT || L->status == RN_MEMORY || L->status == RN_BYTECODE)) return;
    L->status = RN_OK;
    L->error[0] = '\0';
    L->message_offset = 0;
    L->pending_exception = L->unwind_target = L->unwind_value = rn_nil();
}

bool rn_fail(rn_State *L, rn_Status status, const char *fmt, ...)
{
    if (!L || L->status != RN_OK) return false;
    L->status = status;
    size_t used = 0;
    const Frame *f = L->frame;
    if (f && f->fn && f->fn->source) {
        int n = snprintf(L->error, sizeof L->error, "%.160s:%u: ",
                         f->fn->source->data, (unsigned)f->line);
        if (n > 0 && (size_t)n < sizeof L->error) used = (size_t)n;
    }
    L->message_offset = used;
    va_list args;
    va_start(args, fmt);
    vsnprintf(L->error + used, sizeof L->error - used, fmt, args);
    va_end(args);
    return false;
}

bool rn_push(rn_State *L, Value v)
{
    if (L->top >= RN_STACK_MAX) return rn_fail(L, RN_LIMIT, "value stack limit exceeded");
    L->stack[L->top++] = v;
    return true;
}

bool rn_enter(rn_State *L)
{
    if (L->depth >= L->config.call_limit)
        return rn_fail(L, RN_LIMIT, "call depth limit exceeded");
    L->depth++;
    return true;
}

void rn_leave(rn_State *L) { if (L->depth) L->depth--; }

void rn_interrupt(rn_State *L, bool requested)
{
    if (L) atomic_store_explicit(&L->interrupted, requested, memory_order_relaxed);
}

bool rn_charge(rn_State *L, uint64_t cost)
{
    if (L->initializing) return true;
    if (atomic_load_explicit(&L->interrupted, memory_order_relaxed))
        return rn_fail(L, RN_LIMIT, "execution interrupted");
    if (cost > L->remaining) {
        L->stats.instructions += L->remaining;
        L->remaining = 0;
        return rn_fail(L, RN_LIMIT, "instruction limit exceeded");
    }
    L->remaining -= cost;
    L->stats.instructions += cost;
    return true;
}

bool rn_write(rn_State *L, const char *s, size_t len)
{
    if (len > L->config.output_limit - L->output_used)
        return rn_fail(L, RN_LIMIT, "output limit exceeded");
    L->output_used += len;
    if (len && L->config.write) {
        if (L->writing) return rn_fail(L, RN_API, "recursive writer");
        size_t base = L->base, top = L->top;
        L->base = top;
        L->writing = true;
        L->config.write(L->config.write_data, s, len);
        L->writing = false;
        L->base = base;
        L->top = top;
    }
    return L->status == RN_OK;
}
