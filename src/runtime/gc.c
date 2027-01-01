#include "spares.h"
#include "api/userdata.h"

/* The grey list lives in object headers. Collection itself never allocates,
 * including during recovery from a memory limit or on deep cyclic graphs. */
static void mark(rn_State *L, void *ptr)
{
    Obj *o = ptr;
    if (!o || o->marked) return;
    o->marked = true;
    if (o->type == RN_BIGINT) return;
    if (o->type == RN_STRING && !((String *)o)->storage) return;
    /* Slot counts never change and opaque native bytes contain no GC edges. */
    if (o->type == RN_USERDATA && !((Userdata *)o)->count) return;
    o->gray = L->gray;
    L->gray = o;
}

static void visit(rn_State *L, Value v)
{
    if (v.type >= RN_STRING && v.type != RN_NATIVE) mark(L, v.as.obj);
}

static void gc_values(rn_State *L, const Value *v, size_t count)
{
    for (size_t i = 0; i < count; i++) visit(L, v[i]);
}

static void gc_hash_range(rn_State *L, Hash *h, size_t begin, size_t end)
{
    /* Host reference keys are always immediate integer handles. */
    if (h == L->registry) {
        for (size_t i = begin; i < end; ++i) visit(L, h->entries[i].value);
    } else {
        for (size_t i = begin; i < end; ++i) {
            visit(L, h->entries[i].key);
            visit(L, h->entries[i].value);
        }
    }
}

static void gc_fields(rn_State *L, Fields *fields)
{
    if (!fields) return;
    if (fields->large) {
        mark(L, fields->large);
        return;
    }
    for (size_t i = 0; i < fields->len; ++i) {
        mark(L, fields->entries[i].name);
        visit(L, fields->entries[i].value);
    }
}

static inline void gc_instance(rn_State *L, Obj *o)
{
    Instance *i = (Instance *)o;
    mark(L, i->klass);
    mark(L, i->singleton);
    gc_fields(L, i->ivars);
    if (o->size == sizeof(Enumerator) && i->klass == L->enumerator_class) {
        Enumerator *e = (Enumerator *)o;
        visit(L, e->source);
        visit(L, e->stride);
        visit(L, e->parameter);
        mark(L, e->walk);
    }
}

static void gc_trace(rn_State *L, Obj *o)
{
    switch (o->type) {
    case RN_USERDATA:
        gc_values(L, userdata_values((Userdata *)o), ((Userdata *)o)->count);
        break;
    case RN_STRING: mark(L, ((String *)o)->storage); break;
    case RN_ARRAY: {
        Array *a = (Array *)o;
        gc_values(L, a->items, a->len);
        break;
    }
    case RN_HASH: {
        Hash *h = (Hash *)o;
        mark(L, h->defaults);
        gc_hash_range(L, h, 0, h->len);
        break;
    }
    case RN_RANGE_VALUE: {
        Range *r = (Range *)o;
        visit(L, r->start);
        visit(L, r->end);
        break;
    }
    case RN_CLASS: {
        Class *c = (Class *)o;
        mark(L, c->name);
        mark(L, c->super);
        mark(L, c->origin);
        mark(L, c->outer);
        mark(L, c->methods);
        mark(L, c->singleton);
        mark(L, c->constants);
        gc_fields(L, c->ivars);
        mark(L, c->classvars);
        break;
    }
    case RN_OBJECT: gc_instance(L, o); break;
    case RN_FUNCTION: {
        Function *f = (Function *)o;
        mark(L, f->name);
        mark(L, f->source);
        gc_values(L, f->constants, f->const_count);
        break;
    }
    case RN_ENV: {
        Env *e = (Env *)o;
        mark(L, e->parent);
        gc_values(L, e->values, e->count);
        break;
    }
    case RN_PROC: {
        Proc *p = (Proc *)o;
        mark(L, p->fn);
        mark(L, p->env);
        mark(L, p->owner);
        visit(L, p->self);
        visit(L, p->block);
        break;
    }
    }
}

static void destroy(rn_State *L, Obj *o)
{
    switch (o->type) {
    case RN_CLASS: case RN_OBJECT: {
        Fields *fields = o->type == RN_CLASS ? ((Class *)o)->ivars : ((Instance *)o)->ivars;
        if (fields) rn_resize(L, fields, rn_fields_size(fields), 0);
        break;
    }
    case RN_ARRAY: {
        Array *a = (Array *)o;
        if (!rn_array_embedded(a)) rn_resize(L, a->items, a->cap * sizeof(Value), 0);
        break;
    }
    case RN_HASH: {
        Hash *h = (Hash *)o;
        rn_resize(L, h->entries, h->cap * sizeof(Entry), 0);
        if (h->slots) rn_resize(L, h->slots, h->cap * 2 * sizeof(uint32_t), 0);
        break;
    }
    case RN_FUNCTION: {
        Function *f = (Function *)o;
        if (f->jit) rn_jit_free(L, f);
        rn_resize(L, f->code, f->capacity * sizeof(Insn), 0);
        rn_resize(L, f->constants, f->const_capacity * sizeof(Value), 0);
        break;
    }
    case RN_USERDATA:
        rn_finalize_userdata(L, o);
        break;
    case RN_BIGINT:
        rn_big_free(L, (BigInt *)o);
        break;
    }
    rn_resize(L, o, o->size, 0);
}

void rn_trim_spares(rn_State *L, size_t bytes)
{
    size_t strings = sizeof L->spare_strings / sizeof L->spare_strings[0];
    size_t arrays = sizeof L->spare_arrays / sizeof L->spare_arrays[0];
    /* Drop large tuples first so that making room for unrelated allocations
     * releases fewer cells when the workload mixes several capacities. */
    for (size_t i = strings + arrays; i && bytes; ) {
        --i;
        Obj **slot = i < strings ? &L->spare_strings[i] : &L->spare_arrays[i - strings];
        while (*slot && bytes) {
            Obj *cell = take_spare(L, slot);
            bytes -= bytes < cell->size ? bytes : cell->size;
            rn_resize(L, cell, cell->size, 0);
        }
    }
}

void rn_destroy_heap(rn_State *L)
{
    rn_trim_spares(L, SIZE_MAX);
    while (L->gc_pending) {
        Obj *dead = L->gc_pending;
        L->gc_pending = dead->next;
        destroy(L, dead);
    }
    while (L->objects) {
        Obj *dead = L->objects;
        L->objects = dead->next;
        destroy(L, dead);
    }
}

static void mark_roots(rn_State *L)
{
    rn_invalidate_dispatch(L);
    gc_values(L, L->stack, L->top);
    for (Frame *f = L->frame; f; f = f->prev) {
        mark(L, f->fn);
        mark(L, f->env);
        mark(L, f->owner);
        visit(L, f->self);
        visit(L, f->block);
    }
    mark(L, L->globals);
    mark(L, L->constants);
    mark(L, L->natives);
    mark(L, L->registry);
    mark(L, L->object_class);
    mark(L, L->false_class);
    mark(L, L->module_class);
    mark(L, L->enumerator_class);
    mark(L, L->exception_class);
    mark(L, L->pattern_key_error);
    for (unsigned i = 0; i <= RN_USERDATA; i++) mark(L, L->classes[i]);
    visit(L, L->main);
    visit(L, L->pending_exception);
    visit(L, L->unwind_target);
    visit(L, L->unwind_value);
}

/* Inline arrays and short strings share one allowance. String backing
 * objects are traced and swept independently. */
static size_t spare_allowance(const rn_State *L)
{
    size_t allowance = L->config.memory_limit / 32;
    return allowance < 65536 ? allowance : 65536;
}

static void reclaim(rn_State *L, Obj *o, size_t allowance)
{
    if (allowance > L->spare_bytes && o->size <= allowance - L->spare_bytes) {
        Obj **slot = spare_slot(L, o->type, o->size);
        if (slot && (!*slot || (*slot)->size == o->size) &&
            (o->type != RN_ARRAY || !((Array *)o)->items || rn_array_embedded((Array *)o))) {
            o->next = *slot;
            *slot = o;
            L->spare_bytes += o->size;
            return;
        }
    }
    destroy(L, o);
}

static bool gc_finish(rn_State *L)
{
    /* Double the live heap while small, then use smaller proportional
     * growth. Keep a gap near the quota to avoid rescanning on every op. */
    size_t used = L->stats.memory_used - L->spare_bytes;
    size_t room = L->config.memory_limit - used;
    size_t growth = used < 262144 ? used : used / 2;
    if (growth > room / 2) growth = room / 2;
    if (growth < 8192) growth = room < 8192 ? room : 8192;
    /* Keep headroom for unrelated allocations without immediately
     * triggering another collection on a full list of spare cells. */
    size_t limit = growth - growth / 32;
    if (L->spare_bytes > limit) {
        /* In incremental mode every release of an excess cell costs a
         * unit. Allocations between steps can change the available room. */
        if (L->gc_phase == RN_GC_SWEEP) {
            rn_trim_spares(L, 1);
            return false;
        }
        rn_trim_spares(L, L->spare_bytes - limit);
    }
    L->stats.collections++;
    L->gc_threshold = used + growth;
    if (!room) L->gc_threshold = SIZE_MAX;
    return true;
}

static void collect_heap(rn_State *L, bool automatic)
{
    /* Unmatched cells consume quota but should not trigger early cycles. */
    rn_trim_spares(L, SIZE_MAX);
    if (automatic && L->stats.memory_used < L->gc_threshold) return;
    mark_roots(L);
    while (L->gray) {
        Obj *o = L->gray;
        L->gray = o->gray;
        gc_trace(L, o);
    }
    size_t allowance = automatic ? spare_allowance(L) : 0;
    Obj **link = &L->objects;
    while (*link) {
        Obj *o = *link;
        if (o->marked) {
            o->marked = false;
            link = &o->next;
        } else {
            *link = o->next;
            reclaim(L, o, allowance);
        }
    }
    gc_finish(L);
}

void rn_gc_keep(rn_State *L, Obj *obj)
{
    mark(L, obj);
}

void rn_gc_snapshot(rn_State *L, Obj *obj)
{
    mark(L, obj);
    gc_trace(L, obj);
    obj->scanned = true;
}

/* A scan cursor never keeps pointers into storage that a script can
 * reallocate. Bound the original extent so repeated appends cannot
 * indefinitely extend the current mark. */
static bool trace_part(rn_State *L, Obj *o)
{
    if (o->scanned) return true;
    const Value *values = NULL;
    size_t count;
    switch (o->type) {
    case RN_USERDATA:
        values = userdata_values((Userdata *)o);
        count = ((Userdata *)o)->count;
        break;
    case RN_ARRAY:
        values = ((Array *)o)->items;
        count = ((Array *)o)->len;
        break;
    case RN_HASH:
        if (!L->gc_index) mark(L, ((Hash *)o)->defaults);
        count = ((Hash *)o)->len;
        break;
    case RN_FUNCTION: {
        Function *fn = (Function *)o;
        if (!L->gc_index) {
            mark(L, fn->name);
            mark(L, fn->source);
        }
        values = fn->constants;
        count = fn->const_count;
        break;
    }
    case RN_ENV:
        if (!L->gc_index) mark(L, ((Env *)o)->parent);
        values = ((Env *)o)->values;
        count = ((Env *)o)->count;
        break;
    default:
        gc_trace(L, o);
        return true;
    }
    if (!L->gc_index || count < L->gc_end) L->gc_end = count;
    size_t begin = L->gc_index;
    if (begin >= L->gc_end) return true;
    Hash *h = o->type == RN_HASH ? (Hash *)o : NULL;
    size_t chunk = h && h != L->registry ? 8 : 16;
    size_t left = L->gc_end - begin;
    size_t end = begin + (left < chunk ? left : chunk);
    if (h) gc_hash_range(L, h, begin, end);
    else gc_values(L, values + begin, end - begin);
    L->gc_index = end;
    return L->gc_index >= L->gc_end;
}

static size_t gc_advance(rn_State *L, size_t budget)
{
    if (L->gc_phase == RN_GC_IDLE) {
        if (!L->config.gc_step) rn_trim_spares(L, SIZE_MAX);
        mark_roots(L);
        L->gc_phase = RN_GC_MARK;
        return 1;
    }
    if (L->gc_phase == RN_GC_MARK) {
        /* Age out unmatched cells from the previous cycle. Never drain
         * a whole cache in the root snapshot of an incremental state. */
        if (L->spare_bytes) {
            rn_trim_spares(L, 1);
            return 1;
        }
        /* Instance fields never need the container cursor. Trace freshly
         * discovered instances while hot, leaving an outer array or hash
         * suspended. Each instance still costs a full work unit. */
        if (L->gray && L->gray->type == RN_OBJECT) {
            size_t n = 0;
            do {
                Obj *o = L->gray;
                L->gray = o->gray;
                if (!o->scanned) gc_instance(L, o);
                o->scanned = true;
            } while (++n < budget && L->gray && L->gray->type == RN_OBJECT);
            return n;
        }
        if (!L->gc_scan && L->gray) {
            L->gc_scan = L->gray;
            L->gray = L->gray->gray;
            L->gc_index = 0;
        }
        if (L->gc_scan) {
            if (trace_part(L, L->gc_scan)) {
                L->gc_scan->scanned = true;
                L->gc_scan = NULL;
            }
            return 1;
        }
        rn_invalidate_dispatch(L);
        L->gc_pending = L->objects;
        L->objects = NULL;
        L->gc_phase = RN_GC_SWEEP;
        return 1;
    }
    /* Update both heap lists on each iteration, including before a
     * destructor runs. The caller supplies a nonzero remaining budget. */
    if (L->gc_pending) {
        size_t n = 0, allowance = L->config.gc_step ? spare_allowance(L) : 0;
        do {
            Obj *o = L->gc_pending;
            L->gc_pending = o->next;
            if (o->marked) {
                o->marked = o->scanned = false;
                o->next = L->objects;
                L->objects = o;
            } else reclaim(L, o, allowance);
        } while (++n < budget && L->gc_pending);
        return n;
    }
    if (gc_finish(L)) L->gc_phase = RN_GC_IDLE;
    return 1;
}

bool rn_gcstep(rn_State *L, size_t work)
{
    if (!L || L->writing || L->initializing || L->finalizing) return false;
    if (!work) work = 64;
    size_t units = 0;
    do {
        units += gc_advance(L, work - units);
    } while (L->gc_phase != RN_GC_IDLE && units < work);
    ++L->stats.gc_steps;
    if (units > L->stats.gc_max_step) L->stats.gc_max_step = units;
    return L->gc_phase == RN_GC_IDLE;
}

void rn_gc(rn_State *L)
{
    if (!L || L->writing || L->initializing || L->finalizing) return;
    /* Finish any prior snapshot, then also free objects dropped since it. */
    while (L->gc_phase != RN_GC_IDLE) gc_advance(L, SIZE_MAX);
    collect_heap(L, false);
}

void rn_safepoint(rn_State *L)
{
    if (L->stats.memory_used < L->gc_threshold || L->writing || L->initializing) return;
    if (L->config.gc_step || L->gc_phase != RN_GC_IDLE) {
        if (!rn_gcstep(L, L->config.gc_step)) L->gc_threshold = 0;
    } else collect_heap(L, true);
}
