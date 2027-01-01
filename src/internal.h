#ifndef RN_INTERNAL_H
#define RN_INTERNAL_H
#include "rubynho.h"
#include "bytecode.h"
#include <string.h>
#include <limits.h>
#include <stdatomic.h>

#ifndef RN_STACK_MAX
#define RN_STACK_MAX 2048
#endif
_Static_assert(RN_STACK_MAX >= 128 && RN_STACK_MAX <= 65535,
               "stack capacity must fit bytecode operands");
#define RN_MAX_DEPTH 96
#define RN_PARSE_DEPTH 128
#define RN_SOURCE_MAX (4u*1024u*1024u)

typedef struct Obj Obj;
typedef struct String String;
typedef struct Array Array;
typedef struct Hash Hash;
typedef struct Class Class;
typedef struct Instance Instance;
typedef struct Range Range;
typedef struct Function Function;
typedef struct Env Env;
typedef struct Proc Proc;
typedef struct BigInt BigInt;

typedef struct {
    rn_Type type;
    union {
        bool boolean;
        int64_t i;
        double f;
        rn_CFunction native;
        Obj *obj;
        String *str;
        Array *array;
        Hash *hash;
        Class *klass;
        Instance *instance;
        Range *range;
        Function *fn;
        Proc *proc;
        BigInt *big;
    } as;
} Value;
static inline Value rn_nil(void) { return (Value){.type=RN_NIL}; }
static inline Value rn_bool(bool b) { return (Value){.type=RN_BOOL,.as.boolean=b}; }
static inline Value rn_int(int64_t i) { return (Value){.type=RN_INTEGER,.as.i=i}; }
static inline Value rn_float(double f) { return (Value){.type=RN_FLOAT,.as.f=f}; }
static inline Value rn_native(rn_CFunction f) { return (Value){.type=RN_NATIVE,.as.native=f}; }
static inline Value rn_obj(rn_Type type, void *p) {
    return p ? (Value){.type=type,.as.obj=p} : rn_nil();
}
static inline bool rn_truthy(Value v) { return v.type!=RN_NIL && (v.type!=RN_BOOL || v.as.boolean); }
static inline bool rn_isstr(Value v) { return v.type==RN_STRING || v.type==RN_SYMBOL; }
static inline bool rn_isnum(Value v) { return v.type==RN_INTEGER || v.type==RN_FLOAT || v.type==RN_BIGINT; }
struct Obj {
    Obj *next, *gray;
    uint32_t size;
    uint8_t type;
    bool marked, scanned;
};
struct String {
    Obj obj;
    size_t len;
    uint64_t hash;
    String *storage;
    char *data;
    unsigned locks;
    bool frozen;
    uint8_t ivar_hint; /* One-based candidate, always verified on the receiver. */
    uint16_t chars; /* Zero if unknown, UINT16_MAX for ASCII, else character count. */
    char bytes[];
};
/* A C11 external inline lets speed builds fold known names and size builds
 * share one out-of-line comparison across all translation units. */
inline bool rn_name_is(const String *s, const char *name) {
    return s && s->len==strlen(name) && memcmp(s->data,name,s->len)==0;
}
enum { RN_ARRAY_INLINE = 8 };
struct Array {
    Obj obj;
    size_t len, cap;
    Value *items;
    Value initial[];
};
static inline bool rn_array_embedded(const Array *a) {
    return a->obj.size > sizeof(Array) && a->items == a->initial;
}
typedef struct { Value key, value; uint64_t hash; } Entry;
struct Hash { Obj obj; size_t len, cap; Entry *entries; uint32_t *slots; Array *defaults; };
/* The owner traces a small vector directly. A larger map delegates to
 * an ordinary GC-managed hash whose entries retain insertion order. */
enum { RN_SMALL_FIELDS = 8 };
typedef struct { String *name; Value value; } Field;
/* The backing hash may be reclaimed before the owner during sweep.
 * Keep the vector capacity on the owner for independent accounting.
 * Hash entry counts fit uint32_t because the index stores one-based slots. */
typedef struct { uint32_t len, cap; Hash *large; Field entries[]; } Fields;
static inline String *rn_field_name(const Fields *f, size_t i) {
    return f->large ? f->large->entries[i].key.as.str : f->entries[i].name;
}
static inline Value *rn_field_value(Fields *f, size_t i) {
    return f->large ? &f->large->entries[i].value : &f->entries[i].value;
}
static inline size_t rn_fields_size(const Fields *f) {
    return f ? sizeof *f + f->cap * sizeof(Field) : 0;
}
struct Range { Obj obj; Value start, end; bool exclusive, upto; };
struct Class { Obj obj; String *name; Class *super, *origin, *outer; Hash *methods, *singleton, *constants, *classvars; Fields *ivars; bool module, included; };
struct Instance { Obj obj; Class *klass; Fields *ivars; Hash *singleton; uint32_t shape; };
typedef struct {
    Instance instance;
    Value source, stride, parameter;
    Array *walk; /* Private state of external String/Symbol iteration. */
    size_t index;
    uint8_t method;
} Enumerator;
struct Function {
    Obj obj;
    String *name, *source;
    Insn *code;
    size_t count, capacity;
    Value *constants;
    size_t const_count, const_capacity;
    uint32_t locals, arity, min_arity;
    bool block, captures, has_rest, keywords, keyword_required, reject_keywords;
    uint32_t post_count;
    void *jit;
};
struct Env { Obj obj; Env *parent; size_t count; Value values[]; };
struct Proc { Obj obj; Function *fn; Env *env; Value self, block; Class *owner; bool active; };
typedef struct Frame {
    Function *fn;
    Env *env;
    Class *owner;
    Value self, block;
    uint32_t line;
    size_t base;
    struct Frame *prev;
} Frame;

/* Weak dispatch entries are valid only until the next collection or
 * method-table/ancestor edit. No entry keeps a Ruby object alive. */
typedef struct {
    Class *klass, *owner;
    String *name;
    Value method;
} DispatchEntry;

typedef struct {
    const Function *fn;
    uint32_t pc;
    uint16_t arity;
    uint8_t plan, peak;
    DispatchEntry entry;
} CallSite;

struct rn_State {
    rn_Config config;
    rn_Stats stats;
    rn_Status status;
    char error[512];
    Value *stack; /* capacity RN_STACK_MAX, stable, top is first free slot */
    size_t base, top;
    Frame *frame;
    unsigned depth, busy;
    size_t output_used;
    uint64_t remaining;
    atomic_bool interrupted;
    bool initializing, writing, callback_keywords, finalizing;
    Obj *objects, *gray, *spare_arrays[RN_ARRAY_INLINE + 1];
    Obj *spare_strings[4];
    enum { RN_GC_IDLE, RN_GC_MARK, RN_GC_SWEEP } gc_phase;
    uint32_t spare_bytes; /* Part of memory_used, bounded by 64 KiB. */
    Obj *gc_scan, *gc_pending;
    size_t gc_threshold, gc_index, gc_end;
    Hash *globals, *constants, *natives, *registry;
    int64_t next_ref;
    Class *enumerator_class, *module_class, *exception_class, *pattern_key_error, *false_class, *object_class, *classes[RN_USERDATA+1];
    Value main, unwind_target, unwind_value;
    /* A keyword argument belongs to a call, never to the underlying Hash.
     * The caller keeps this slot rooted until dispatch returns. */
    const Value *keyword_slot;
    Value pending_exception;
    size_t message_offset;
    DispatchEntry dispatch[8];
    CallSite sites[16];
    struct ShapeTable *shapes;
    struct UserMethods *user_methods;
};

static inline void rn_invalidate_dispatch(rn_State *L) {
    memset(L->dispatch, 0, sizeof L->dispatch);
    memset(L->sites, 0, sizeof L->sites);
}
void rn_shapes_free(rn_State *L);
Value *rn_shape_slot(rn_State *L, Value self, String *name);
void rn_finalize_userdata(rn_State *L, Obj *o);
void rn_free_usermethods(rn_State *L);
rn_CFunction rn_usermethod(rn_State *L, Value receiver, const String *name);
bool rn_invoke_usermethod(rn_State *L, Value receiver, rn_CFunction fn, int argc,
                          const Value *argv, Value *out);
bool rn_begin_call(rn_State *L);
bool rn_verify_bytecode(rn_State *L, const Function *fn);

/* Root: memory, GC, state, sandbox. NULL returned on error with L->status set.
 * rn_alloc_obj zero-initializes. rn_resize uses exact old/new byte sizes.
 * GC is explicit or at safe points, never implicit inside an allocation. */
bool rn_fail(rn_State *L, rn_Status status, const char *fmt, ...);
bool rn_reserve(rn_State *L, size_t bytes);
void rn_release(rn_State *L, size_t bytes);
void rn_trim_spares(rn_State *L, size_t bytes);
void *rn_resize(rn_State *L, void *ptr, size_t old_size, size_t new_size);
void *rn_alloc_obj(rn_State *L, rn_Type type, size_t size);
String *rn_string_new(rn_State *L, size_t len);
uint64_t rn_string_hash_extend(uint64_t h, const char *data, size_t len);
uint64_t rn_string_hash(const char *data, size_t len);
bool rn_hash_find_bytes(const Hash *h, const char *data, size_t len, rn_Type type, Value *out);
bool col_equal_budget(rn_State *L, Value a, Value b, bool *out);
void rn_string_seal(String *s);
String *rn_string(rn_State *L, const char *data, size_t len);
Value rn_str(rn_State *L, const char *data, size_t len);
Value rn_symbol(rn_State *L, const char *data, size_t len);
bool rn_charge(rn_State *L, uint64_t cost);
static inline bool rn_tick(rn_State *L) {
    if (!L->remaining || atomic_load_explicit(&L->interrupted, memory_order_relaxed))
        return rn_charge(L, 1);
    --L->remaining;
    ++L->stats.instructions;
    return true;
}
bool rn_write(rn_State *L, const char *s, size_t len);
bool rn_enter(rn_State *L);
void rn_leave(rn_State *L);
void rn_safepoint(rn_State *L);
/* Snapshot-at-the-beginning barriers. Preserve an old edge before
 * overwriting it. Moving a range across a partially scanned cursor
 * requires tracing the old container once before the move. */
void rn_gc_keep(rn_State *L, Obj *obj);
void rn_gc_snapshot(rn_State *L, Obj *obj);
static inline void rn_gc_preserve(rn_State *L, Value old) {
    if (L->gc_phase == RN_GC_MARK && old.type >= RN_STRING && old.type != RN_NATIVE)
        rn_gc_keep(L, old.as.obj);
}
static inline void rn_gc_before_bulk(rn_State *L, Obj *o) {
    if (L->gc_phase == RN_GC_MARK && !o->scanned) rn_gc_snapshot(L, o);
}
bool rn_push(rn_State *L, Value v);

/* compiler */
Function *rn_compile(rn_State *L, const char *source, size_t len, const char *name);

/* vm. Caller roots args and receiver on stack across calls. */
bool rn_execute(rn_State *L, Function *fn, Value self, Class *owner, Env *parent,
                int argc, const Value *argv, Value block, Value *out);
bool rn_call_proc(rn_State *L, Value proc, int argc, const Value *argv, Value *out);
/* api */
bool rn_invoke_native(rn_State *L, rn_CFunction fn, int argc, const Value *argv, Value *out);

/* jit */
bool rn_jit_loop(rn_State *L, Function *fn, size_t header, size_t tail,
                 Value *locals, size_t nlocals, size_t *next_pc);
void rn_jit_free(rn_State *L, Function *fn);

/* object */
bool rn_init_classes(rn_State *L);
Class *rn_class_of(rn_State *L, Value v);
bool rn_send(rn_State *L, Value recv, String *name, int argc, const Value *argv, Value block, Value *out);
bool rn_super(rn_State *L, Class *owner, Value recv, String *name, int argc, const Value *argv, Value block, Value *out);
bool rn_define(rn_State *L, Class *owner, Value recv, Function *fn, bool singleton);
bool rn_open_class(rn_State *L, Class *owner, Value super, Function *body, bool module, Class **out);
bool rn_ivar_defined(Value recv, String *name);
bool rn_get_ivar(rn_State *L, Value recv, String *name, Value *out);
bool rn_set_ivar(rn_State *L, Value recv, String *name, Value value);
bool rn_get_scoped_const(rn_State *L, Class *owner, String *name, Value *out);
bool rn_get_const(rn_State *L, Class *owner, String *name, Value *out);
bool rn_set_const(rn_State *L, Class *owner, String *name, Value value);

/* collections. Misses return nil. */
Array *rn_array(rn_State *L, size_t capacity);
Array *rn_array_copy(rn_State *L, const Value *values, size_t count);
bool rn_array_push(rn_State *L, Array *a, Value v);
bool rn_array_set(rn_State *L, Array *a, int64_t index, Value v);
Value rn_array_get(const Array *a, int64_t index);
Hash *rn_hash(rn_State *L);
bool rn_hash_set(rn_State *L, Hash *h, Value key, Value v);
Value rn_hash_get(const Hash *h, Value key);
bool rn_hash_find(const Hash *h, Value key, Value *out);
bool rn_table_set(rn_State *L, Hash *h, String *name, Value v);
Value rn_table_get(const Hash *h, const String *name);
bool rn_equal(Value a, Value b);

/* numeric. Handles all operators including non-numeric via dispatch. */
bool rn_binary(rn_State *L, Op op, Value a, Value b, Value *out);
bool rn_unary(rn_State *L, Op op, Value a, Value *out);
bool rn_parse_integer(rn_State *L, const char *s, size_t len, int base, Value *out);
String *rn_big_string(rn_State *L, BigInt *n, int base);
double rn_big_double(const BigInt *n);
int rn_numeric_compare(Value a, Value b);
uint64_t rn_big_hash(const BigInt *n);
void rn_big_free(rn_State *L, BigInt *n);

/* string */
String *rn_format(rn_State *L, Value v, bool inspect);

/* Built-in dispatch: return true when handled. false with RN_OK = unhandled.
 * Object team orchestrates. All temporarily unrooted heap values must be
 * protected across VM calls by storing them on the stack. */
#define RN_METHOD_ARGS rn_State *L, Value recv, String *name, int argc, const Value *argv, Value block, Value *out
bool rn_numeric_method(RN_METHOD_ARGS);
bool rn_string_method(RN_METHOD_ARGS);
bool rn_collection_method(RN_METHOD_ARGS);
bool rn_core_method(RN_METHOD_ARGS);
#endif
