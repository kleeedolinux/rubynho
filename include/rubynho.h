#ifndef RUBYNHO_H
#define RUBYNHO_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RN_VERSION "1.0.0"
#define RN_VERSION_MAJOR 1
#define RN_VERSION_MINOR 0
#define RN_VERSION_PATCH 0
typedef struct rn_State rn_State;
typedef enum {
    RN_OK, RN_SYNTAX, RN_RUNTIME, RN_TYPE, RN_ARGUMENT, RN_NAME,
    RN_RANGE, RN_ZERO_DIVISION, RN_LIMIT, RN_MEMORY, RN_API, RN_KEY, RN_INDEX, RN_BYTECODE
} rn_Status;
typedef enum {
    RN_NONE = -1, RN_NIL, RN_BOOL, RN_INTEGER, RN_FLOAT, RN_STRING,
    RN_SYMBOL, RN_ARRAY, RN_HASH, RN_RANGE_VALUE, RN_CLASS, RN_OBJECT,
    RN_FUNCTION, RN_NATIVE, RN_PROC, RN_BIGINT, RN_ENV, RN_USERDATA
} rn_Type;

/* Callbacks see their own arguments from index 1. Return 0 or 1 results, or rn_error(). */
typedef int (*rn_CFunction)(rn_State *L);
/* The writer borrows its bytes until return and must not reenter the state. */
typedef void (*rn_Writer)(void *data, const char *bytes, size_t length);
typedef bool (*rn_DumpWriter)(void *data, const void *bytes, size_t len);
typedef enum { RN_BC_V1 = 1, RN_BC_COMPACT = 2 } rn_BytecodeFormat;
/* Descriptors must outlive their instances. Never reenter from a finalizer. */
typedef struct {
    const char *name;
    void (*finalize)(void *payload, size_t size);
} rn_UserType;
/* Initialize with rn_default_config(). Zero limits select the defaults.
 * A null writer discards output. Context pointers remain host-owned. */
typedef struct {
    size_t memory_limit;
    uint64_t instruction_limit;
    bool jit;
    bool native_jit;
    size_t output_limit;
    unsigned call_limit;
    rn_Writer write;
    void *write_data;
    void *userdata; /* Host-owned context shared by native functions. */
    size_t gc_step; /* Automatic incremental work per VM safe point. 0 selects full GC. */
} rn_Config;
typedef struct {
    size_t memory_used, peak_memory, collections;
    uint64_t instructions, jit_compiles, jit_entries, jit_exits, jit_native_entries;
    uint64_t cache_hits, cache_misses, shape_hits, shape_count, specialized_ops;
    uint64_t gc_steps, gc_max_step;
    uint64_t inlined_calls;
} rn_Stats;

/* Version of the linked runtime. This constant string needs no state. */
const char *rn_version(void);
/* Each state is isolated. Use it from one thread at a time. */
rn_Config rn_default_config(void);
rn_State *rn_newstate(const rn_Config *config);
rn_State *rn_open(void);
void *rn_userdata(const rn_State *L);
/* VM-owned full userdata, distinct from the host context. */
void *rn_newuserdata(rn_State *L, size_t size, const rn_UserType *type);
/* Optional nil-initialized slots 1..slots, traced with the userdata.
 * Up to 65535 slots. Get pushes a copy. Set consumes the top on success. */
void *rn_newuserdatauv(rn_State *L, size_t size, const rn_UserType *type, unsigned slots);
unsigned rn_uservaluecount(const rn_State *L, int index);
bool rn_getiuservalue(rn_State *L, int index, unsigned slot);
bool rn_setiuservalue(rn_State *L, int index, unsigned slot);
void *rn_touserdata(const rn_State *L, int index, const rn_UserType *type);
size_t rn_userdatasize(const rn_State *L, int index);
bool rn_checkuserdata(rn_State *L, int index, const rn_UserType *type, void **out);
/* Require descriptor identity and an exact payload size. */
bool rn_checkpayload(rn_State *L, int index, const rn_UserType *type, size_t size, void **out);
/* Register a method on this type in this state. Slot 1 is the receiver.
 * A null callback removes the registration. */
bool rn_setusermethod(rn_State *L, const rn_UserType *type, const char *name, rn_CFunction fn);
/* Apply a counted table atomically. NULL callbacks remove methods, and
 * the last entry for a repeated name wins. Names are copied by the state. */
typedef struct {
    const char *name;
    rn_CFunction fn;
} rn_UserMethod;
bool rn_setusermethods(rn_State *L, const rn_UserType *type,
                       const rn_UserMethod *methods, size_t count);
void rn_close(rn_State *L);
void rn_gc(rn_State *L);
/* Start or continue a cycle. Zero requests 64 units. True on completion. */
bool rn_gcstep(rn_State *L, size_t work);
rn_Stats rn_stats(const rn_State *L);
/* The only operation allowed from another thread. Keep L alive until the
 * caller has finished. true requests cancellation until explicitly cleared. */
void rn_interrupt(rn_State *L, bool requested);
void rn_setjit(rn_State *L, bool enabled);
/* Diagnostics belong to the state and change on the next load or call. */
const char *rn_lasterror(const rn_State *L);
rn_Status rn_status(const rn_State *L);
void rn_clearerror(rn_State *L);
int rn_error(rn_State *L, const char *message);

/* A successful load pushes a callable. A protected call consumes callable
 * and arguments and leaves one result. Evaluation combines both operations.
 * A failed call consumes its operands when the stack shape is valid.
 * rn_callmethod takes a receiver in place of the callable. */
rn_Status rn_loadbuffer(rn_State *L, const char *source, size_t len, const char *name);
rn_Status rn_loadstring(rn_State *L, const char *source);
/* Dump without popping. rn_dump retains the original v1 wire format.
 * Only load trusted bytecode from a compatible build. */
bool rn_dump(rn_State *L, int index, rn_DumpWriter writer, void *data);
bool rn_dumpx(rn_State *L, int index, rn_BytecodeFormat format, rn_DumpWriter writer, void *data);
/* A NULL buffer with zero capacity queries the exact size. A short buffer
 * reports RN_LIMIT and the required size. Discard partial bytes on error. */
bool rn_dumpbuffer(rn_State *L, int index, rn_BytecodeFormat format,
                   void *buffer, size_t capacity, size_t *size);
rn_Status rn_loadbytecode(rn_State *L, const void *bytes, size_t len);
rn_Status rn_pcall(rn_State *L, int nargs);
rn_Status rn_eval(rn_State *L, const char *source);
rn_Status rn_evalbuffer(rn_State *L, const char *source, size_t len, const char *name);
rn_Status rn_callmethod(rn_State *L, const char *name, int nargs);
/* Reuse a nonempty Symbol below the receiver. Resolve index before the call.
 * An invalid name or index leaves all slots in place. The Symbol stays rooted
 * on the stack, including when the method raises. */
rn_Status rn_callmethodat(rn_State *L, int index, int nargs);
/* The keyword variants count a final Hash in nargs and pass it as **hash.
 * An empty hash contributes no arguments. Other calls keep hashes positional.
 * rn_haskeywords reports how the current C callback was entered. */
rn_Status rn_pcallkw(rn_State *L, int nargs);
rn_Status rn_callmethodkw(rn_State *L, const char *name, int nargs);
rn_Status rn_callmethodatkw(rn_State *L, int index, int nargs);
bool rn_haskeywords(const rn_State *L);

/* Indices start at 1. The topmost slot is -1. rn_settop(L, 0) clears the
 * visible frame. Failure of a boolean mutation leaves stack height unchanged. */
int rn_gettop(const rn_State *L);
/* Queries leave status unchanged. An absent slot has absolute index 0.
 * Check space for extra pushes on the fixed stack, including hidden frames. */
int rn_absindex(const rn_State *L, int index);
bool rn_checkstack(const rn_State *L, int extra);
bool rn_settop(rn_State *L, int index);
bool rn_pop(rn_State *L, int count);
/* Resolve all indices before editing. Positive rotations move values toward
 * the top, wrapping within [index, top]. The magnitude must fit that range. */
bool rn_copy(rn_State *L, int from, int to);
bool rn_rotate(rn_State *L, int index, int shift);
bool rn_insert(rn_State *L, int index);  /* Move the top value to index. */
bool rn_remove(rn_State *L, int index);  /* Close the gap after removal. */
bool rn_replace(rn_State *L, int index); /* Copy the top to index and pop. */
bool rn_pushvalue(rn_State *L, int index);
bool rn_pushnil(rn_State *L);
bool rn_pushboolean(rn_State *L, bool value);
bool rn_pushinteger(rn_State *L, int64_t value);
bool rn_pushnumber(rn_State *L, double value);
bool rn_pushstring(rn_State *L, const char *value);
bool rn_pushlstring(rn_State *L, const char *value, size_t len);
/* Copies a non-null, NUL-terminated name into a Ruby Symbol. */
bool rn_pushsymbol(rn_State *L, const char *name);
bool rn_pushcfunction(rn_State *L, rn_CFunction fn);
rn_Type rn_type(const rn_State *L, int index);
const char *rn_typename(rn_Type type);
bool rn_toboolean(const rn_State *L, int index);
int64_t rn_tointeger(const rn_State *L, int index);
double rn_tonumber(const rn_State *L, int index);
/* Borrowed bytes expire on mutation, including through a Ruby alias,
 * when the string leaves the stack, or when the state closes. */
const char *rn_tolstring(const rn_State *L, int index, size_t *len);
const char *rn_tostring(const rn_State *L, int index);
bool rn_isinteger(const rn_State *L, int index);
bool rn_isnumber(const rn_State *L, int index);
bool rn_isstring(const rn_State *L, int index);
bool rn_isnil(const rn_State *L, int index);

/* Checked conversions report RN_TYPE and leave output unchanged on mismatch. */
bool rn_checkinteger(rn_State *L, int index, int64_t *out);
bool rn_checknumber(rn_State *L, int index, double *out);
bool rn_checkstring(rn_State *L, int index, const char **out, size_t *len);

/* References belong to one state. rn_ref retains the indexed value without
 * popping it. rn_getref pushes the value. rn_unref releases the handle. */
typedef int64_t rn_Ref;
#define RN_NOREF INT64_C(0)
rn_Ref rn_ref(rn_State *L, int index);
bool rn_getref(rn_State *L, rn_Ref ref);
bool rn_unref(rn_State *L, rn_Ref ref);

/* Capitalized names access constants. Other names access Ruby globals,
 * with an optional leading $. A missing unprefixed name can resolve to
 * a registered function. Getters push one value. Setters consume one. */
bool rn_register(rn_State *L, const char *name, rn_CFunction fn);
bool rn_getglobal(rn_State *L, const char *name);
bool rn_setglobal(rn_State *L, const char *name);
/* Array keys start at zero. Hash fields are string keys. A setter resolves
 * the container's stack index before consuming its new value. */
bool rn_newarray(rn_State *L);
bool rn_newhash(rn_State *L);
size_t rn_len(const rn_State *L, int index);
bool rn_geti(rn_State *L, int index, int64_t key);
bool rn_seti(rn_State *L, int index, int64_t key);
bool rn_getfield(rn_State *L, int index, const char *key);
bool rn_setfield(rn_State *L, int index, const char *key);
/* Symbol-keyed hash fields, including named Ruby keyword arguments. */
bool rn_getkeyword(rn_State *L, int index, const char *key);
bool rn_setkeyword(rn_State *L, int index, const char *key);

#ifdef __cplusplus
}
#endif
#endif
