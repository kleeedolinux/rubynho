#include "internal.h"

/* The grey list lives in object headers. Collection itself never allocates,
 * including during recovery from a memory limit or on deep cyclic graphs. */
static void mark(rn_State *L, void *ptr)
{
    Obj *o = ptr;
    if (!o || o->marked) return;
    o->marked = true;
    if (o->type == RN_BIGINT) return;
    if (o->type == RN_STRING && !((String *)o)->storage) return;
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

static void gc_trace(rn_State *L, Obj *o)
{
    switch (o->type) {
    case RN_STRING: mark(L, ((String *)o)->storage); break;
    case RN_ARRAY: {
        Array *a = (Array *)o;
        gc_values(L, a->items, a->len);
        break;
    }
    case RN_HASH: {
        Hash *h = (Hash *)o;
        mark(L, h->defaults);
        for (size_t i = 0; i < h->len; ++i) {
            visit(L, h->entries[i].key);
            visit(L, h->entries[i].value);
        }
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
        mark(L, c->ivars);
        mark(L, c->classvars);
        break;
    }
    case RN_OBJECT: {
        Instance *i = (Instance *)o;
        mark(L, i->klass);
        mark(L, i->singleton);
        mark(L, i->ivars);
        if (o->size == sizeof(Enumerator) && i->klass == L->enumerator_class) {
            Enumerator *e = (Enumerator *)o;
            visit(L, e->source);
            visit(L, e->stride);
            visit(L, e->parameter);
        }
        break;
    }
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

void rn_release_spares(rn_State *L)
{
    while (L->spare_arrays) {
        Obj *cell = L->spare_arrays;
        L->spare_arrays = cell->next;
        rn_resize(L, cell, cell->size, 0);
    }
}

void rn_destroy_heap(rn_State *L)
{
    rn_release_spares(L);
    while (L->objects) {
        Obj *dead = L->objects;
        L->objects = dead->next;
        destroy(L, dead);
    }
}

static void collect_heap(rn_State *L, bool automatic)
{
    if (!L || L->writing || L->initializing) return;
    rn_release_spares(L);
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
    for (unsigned i = 0; i <= RN_USERDATA; i++) mark(L, L->classes[i]);
    visit(L, L->main);
    visit(L, L->pending_exception);
    visit(L, L->unwind_target);
    visit(L, L->unwind_value);
    while (L->gray) {
        Obj *o = L->gray;
        L->gray = o->gray;
        gc_trace(L, o);
    }
    /* A run of short-lived arrays with the same inline capacity can reuse
     * its cells for one collection cycle. Never retain an external buffer,
     * a live reference, or any storage on an explicit host collection. */
    size_t retained = 0;
    size_t allowance = automatic ? L->config.memory_limit / 32 : 0;
    if (allowance > 65536) allowance = 65536;
    Obj **link = &L->objects;
    while (*link) {
        Obj *o = *link;
        if (o->marked) {
            o->marked = false;
            link = &o->next;
        } else {
            *link = o->next;
            if (o->type == RN_ARRAY && o->size <= allowance - retained &&
                (!L->spare_arrays || L->spare_arrays->size == o->size) &&
                rn_array_embedded((Array *)o)) {
                o->next = L->spare_arrays;
                L->spare_arrays = o;
                retained += o->size;
            } else destroy(L, o);
        }
    }
    L->stats.collections++;
    /* Double the live heap while small, then use smaller proportional
     * growth. Keep a gap near the quota to avoid rescanning on every op. */
    size_t used = L->stats.memory_used - retained;
    size_t room = L->config.memory_limit - used;
    size_t growth = used < 262144 ? used : used / 2;
    if (growth > room / 2) growth = room / 2;
    if (growth < 8192) growth = room < 8192 ? room : 8192;
    /* Keep headroom for unrelated allocations without immediately
     * triggering another collection on a full list of spare cells. */
    while (retained > growth - growth / 8) {
        Obj *cell = L->spare_arrays;
        L->spare_arrays = cell->next;
        retained -= cell->size;
        rn_resize(L, cell, cell->size, 0);
    }
    L->gc_threshold = used + growth;
    if (!room) L->gc_threshold = SIZE_MAX;
}

void rn_gc(rn_State *L)
{
    collect_heap(L, false);
}

void rn_safepoint(rn_State *L)
{
    if (L->stats.memory_used >= L->gc_threshold) collect_heap(L, true);
}
