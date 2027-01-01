# Embedding Rubynho in C

Include [rubynho.h](../include/rubynho.h). Each `rn_State` owns its Ruby objects,
stack and globals. Use one thread at a time per state. Check the result of
`rn_open()` for `NULL` and call `rn_close(L)` once the host has finished with it.

[examples/embed.c](../examples/embed.c) registers a C function, compiles
`twice(20 + 1)` and prints `42`. For one-shot execution, `rn_eval` combines
compilation and a protected call. From the project root, build and run
the example with `make example`. To link another host after `make`, use
`cc -std=c11 -Iinclude host.c build/librubynho.a -lm -o host`.

```c
#include "rubynho.h"
#include <inttypes.h>
#include <stdio.h>

int main(void) {
    rn_State *L = rn_open();
    if (!L) return 1;
    int ok = rn_eval(L, "[10, 42]") == RN_OK &&
             rn_pushinteger(L, 1) &&
             rn_callmethod(L, "[]", 1) == RN_OK &&
             rn_isinteger(L, -1);
    if (ok) printf("%" PRId64 "\n", rn_tointeger(L, -1));
    else fprintf(stderr, "%s\n", rn_status(L) == RN_OK
                 ? "Expected an integer" : rn_lasterror(L));
    rn_close(L);
    return ok ? 0 : 1;
}
```

## The value stack

Positive indices count up from **1** in the current frame. Negative indices
count down from **-1** at the top. Slot 0 is invalid. In the example above the
array is at index 1, the argument is at 2, and Ruby array element **1** is the
second element. The call replaces both slots with one integer.

| Operation | Effect on success |
| --- | --- |
| `rn_gettop(L)` | Returns the number of visible values. |
| `rn_absindex(L, i)` | Returns the positive index of a visible slot or 0 if absent. |
| `rn_checkstack(L, n)` | Tests whether the state has room for `n` more stack slots. |
| `rn_settop(L, n)` | Resizes to `n` slots, padding with nil. Zero clears the frame. For negative indices, -1 keeps the top and -2 drops one. |
| `rn_pop(L, n)` | Removes `n` values. |
| `rn_pushvalue(L, i)` | Duplicates a slot. Objects retain their identity. |
| `rn_copy(L, from, to)` | Overwrites `to` with the value at `from`. Keeps the same height. |
| `rn_rotate(L, i, n)` | Rotates slots `i` through the top by `n` places. Positive shifts move toward the top and wrap. |
| `rn_insert(L, i)` | Moves the top value to `i`, shifting intervening values up one slot. |
| `rn_remove(L, i)` | Drops slot `i` and moves subsequent values down one slot. |
| `rn_replace(L, i)` | Copies the top value into `i`, then pops one slot. With `i = -1`, simply pops. |
| `rn_loadstring`, `rn_loadbuffer` | Push a compiled callable. Use `rn_pushvalue` to retain a copy for repeated calls. |
| `rn_pcall(L, n)` | Replaces a script, Proc or C function followed by `n` arguments with one result. Use zero arguments for a loaded script. |
| `rn_callmethod(L, name, n)` | Replaces a receiver followed by `n` arguments with one result. |
| `rn_pushsymbol(L, name)` | Copies a non-null, NUL-terminated name into a Ruby Symbol and pushes it. |
| `rn_callmethodat(L, i, n)` | Uses the Symbol at index `i` as the method name. Replaces the receiver and `n` arguments with one result. |
| `rn_eval`, `rn_evalbuffer` | Push the result of the script, including nil. |

The buffer variants take a byte count and source name for diagnostics. The
input need only remain valid during compilation. Embedded NUL bytes in source
are errors. Use `rn_pushlstring(L, bytes, len)` to pass binary **data**.

### Reordering arguments

If two arguments are already on top, record the first slot before pushing a
saved callable. Move the callable below the pair without duplicating either
argument.

```c
bool call_pair(rn_State *L, rn_Ref fn) {
    int first = rn_absindex(L, -2);
    if (!first || !rn_checkstack(L, 1) || !rn_getref(L, fn)) return false;
    return rn_insert(L, first) && rn_pcall(L, 2) == RN_OK;
}
```

Absolute indices stay fixed across pushes within a frame. A rearrangement
can change the value at that index. Both queries leave the error status
unchanged. `rn_checkstack` accounts for hidden frames and returns false
for a negative request or a pending error. The stack has fixed capacity.
A successful check reserves no space for the callee or heap allocations.

The five in-place edits resolve indices before changing any slots and need
no spare space. They work even on a full stack. An invalid index or a shift
larger in magnitude than the selected range reports `RN_API` with the
stack unchanged. A shift of zero or a whole range is a no-op. For example,
rotating `[a, b, c, d]` with `rn_rotate(L, 2, 1)` gives `[a, d, b, c]`.
If an error is pending, the edits leave the stack intact. `rn_pop` and
`rn_settop` can still shrink the frame.

## Calling a method every frame

Push the name once with `rn_pushsymbol`, or use a Symbol returned by Ruby.
Keep it below the receiver and its arguments. `rn_callmethodat` reuses the
same name without allocating a temporary string. Ruby can still redefine the
method between calls. The method itself may allocate memory.

```c
/* Keep :tick and the scene on the stack for the whole loop. */
bool run_frames(rn_State *L) {
    int base = rn_gettop(L);
    bool ok = rn_pushsymbol(L, "tick") &&
              rn_eval(L, "class Scene; def tick(n) = n + 1; end; Scene.new") == RN_OK;
    for (int frame = 0; ok && frame < 120; ++frame) {
        ok = rn_pushvalue(L, base + 2) && rn_pushinteger(L, frame) &&
             rn_callmethodat(L, base + 1, 1) == RN_OK &&
             rn_pop(L, 1); /* Discard this frame's result. */
    }
    rn_settop(L, base);
    return ok;
}
```

Indices refer to the stack immediately before the call. In this example,
`-4` also selects `:tick`. A missing index, an index overlapping the receiver
or arguments, or an empty Symbol gives `RN_API`. A different name type gives
`RN_TYPE`. These checks preserve the stack. After a valid call starts, the
Symbol stays on the stack even when Ruby raises. Use `rn_ref` to retain it
across stack resets.

## Passing Ruby keywords

Use `rn_pcallkw` for a callable, `rn_callmethodkw` for a C method name or
`rn_callmethodatkw` for a Symbol on the stack. Include
the final hash in the argument count. These calls unpack it like Ruby's
`**options`, so an empty hash contributes no arguments. A missing slot is
an API error. Passing another type in the final argument slot consumes
the call operands and returns `RN_TYPE`. The ordinary calls pass every
hash as a positional argument.

```c
/* Equivalent to calling the lambda with (6, scale: 7). */
bool scale(rn_State *L) {
    int base = rn_gettop(L);
    if (rn_eval(L, "->(n, scale:) { n * scale }") == RN_OK &&
        rn_pushinteger(L, 6) && rn_newhash(L) &&
        rn_pushinteger(L, 7) && rn_setkeyword(L, -2, "scale") &&
        rn_pcallkw(L, 2) == RN_OK)
        return true;  /* 42 is now on top */
    rn_settop(L, base);
    return false;
}
```

Use `rn_setkeyword` and `rn_getkeyword` for symbol keys such as `:scale`.
The corresponding field functions use string keys such as `"scale"`.
Both can coexist in one hash. Inside a C callback, `rn_haskeywords(L)`
reports whether the final incoming argument holds keywords. Check this
before changing the stack. Nested callbacks each see their own flag.

## Reading values

- `rn_type` returns `RN_NONE` for an absent slot and `RN_NIL` for Ruby nil.
  `rn_typename` returns a printable label. Only nil, false and absent slots
  read as false via `rn_toboolean`. Zero and empty strings are truthy.
- Check `rn_isinteger` before `rn_tointeger` for exact signed 64-bit input.
  The latter also truncates in-range floats towards zero. Unsupported or
  out-of-range conversions return zero. `rn_isnumber` also accepts floats and
  `RN_BIGINT` values. `rn_tonumber` returns a double and may round large integers.
  Numeric getters do not parse strings.
- `rn_pushstring` copies a NUL-terminated string. A null pointer pushes nil.
  `rn_pushlstring(L, NULL, 0)` creates an empty string. `rn_tolstring(L, i, &len)`
  returns borrowed bytes and their length, or `NULL` and zero for a non-string.
  `rn_tostring` omits the length. Keep the string on the stack while using its
  bytes. Mutation through any alias can invalidate the pointer, including
  during a nested Ruby call. Copy the bytes before re-entering Ruby,
  releasing the string or closing the state. Read the pointer again after
  a call if you need the updated string.

For callback arguments, use `rn_checkinteger(L, index, &integer)`,
`rn_checknumber(L, index, &number)` or `rn_checkstring(L, index, &bytes, &length)`.
They return false with `RN_TYPE` on a mismatch and leave the destinations
unchanged. The integer check requires an exact signed 64-bit integer.
The string check accepts a null length pointer.

## Keeping values across calls

Use `rn_ref(L, index)` to retain a Ruby value in a private registry without
popping it or publishing it as a global. The returned integer handle belongs
to that state. `RN_NOREF` indicates failure. Ruby nil has a valid handle.
`rn_getref` pushes the same object. `rn_unref` releases the handle and can run
during error cleanup. A released handle gives `RN_API` on subsequent use.
Closing the state releases all its handles.

```c
/* Keep a compiled script alive after clearing its stack slot. */
bool run_saved(rn_State *L) {
    if (rn_loadstring(L, "6 * 7") != RN_OK) return false;
    rn_Ref script = rn_ref(L, -1);
    rn_pop(L, 1);
    if (script == RN_NOREF) return false;
    bool ok = rn_getref(L, script) && rn_pcall(L, 0) == RN_OK;
    rn_unref(L, script);
    return ok; /* On success, the stack holds 42. */
}
```

## Collections and globals

`rn_newarray` and `rn_newhash` push empty containers. `rn_len` counts elements,
hash entries or string bytes. `rn_geti` and `rn_seti` use zero-based array
indices (negative indices count from the end) or integer hash keys. `rn_getfield`
and `rn_setfield` use hash **string** keys, distinct from Ruby symbols.

```c
/* Publish a Ruby hash as $settings. */
bool publish(rn_State *L) {
    int base = rn_gettop(L);
    if (rn_newhash(L) && rn_pushinteger(L, 60) &&
        rn_setfield(L, -2, "fps") && rn_setglobal(L, "$settings"))
        return true;
    rn_settop(L, base);
    return false;
}
```

Getters push one value, including nil for a missing key. Setters resolve the
container index before popping the top value, and only pop on success.
`rn_getglobal` and `rn_setglobal` use uppercase initial letters for top-level
constants such as `ARGV`. Both `"settings"` and `"$settings"` access the Ruby
global. Only the unprefixed lookup falls back to a registered C function if
the global is absent.

## Native callbacks and failures

Register a callback with `rn_register(L, "name", fn)` or use `rn_pushcfunction`
to put it on the stack. The signature is `int fn(rn_State *L)`. Each invocation
gets a private stack view containing only its arguments. Check arity and types
before reading. Return 1 to pass back the top value, 0 for nil, or
`return rn_error(L, "message");` to report a failure. This sets `RN_RUNTIME`
and returns -1. Temporary slots disappear on return. Nested protected calls
can invoke Ruby on the same state.

A function pushed with `rn_pushcfunction` and published using
`rn_setglobal(L, "$fn")` is callable from Ruby as `$fn.call(42)`. The same
pattern works with a compiled script from `rn_loadstring`, which takes no
arguments. Use `rn_register` for a method called by name.

Set `cfg.userdata` before opening the state and read it with `rn_userdata(L)`
from native functions to access a host-owned context. The host manages its
lifetime. The VM never frees this pointer.

For an individual object, use [typed userdata](userdata.md). Attach a
callback to one type in the current state with `rn_setusermethod`.
The receiver occupies slot 1, followed by the arguments. The VM owns
its storage and invokes the descriptor's optional finalizer once. The C++
example builds with `make userdata`.

To distribute compiled scripts, [dump a function](bytecode.md) with
`rn_dump`, load it with `rn_loadbytecode` in a compatible state and execute
it with `rn_pcall`. Only load bytes from a trusted producer.

Check boolean operations for `false` and status-returning operations against
`RN_OK`. A failed load or evaluation preserves the original stack height.
A negative argument count or too few stack slots gives `RN_API` and leaves
the stack untouched. Once a call starts, failure consumes its receiver or
callable and arguments without pushing a result. Earlier slots survive.
Changes to Ruby objects and output persist.

Read `rn_status(L)` and the state-owned `rn_lasterror(L)` before starting another
load, evaluation or protected call, since each clears prior errors. You can
shrink the stack during cleanup. Call `rn_clearerror(L)` to resume pushing.
Resource failures remain active until execution unwinds.

## Limits and output

Start with `rn_Config cfg = rn_default_config();`, adjust the fields and pass
`&cfg` to `rn_newstate`. Defaults allow 16 MiB of accounted memory, 100 million
instruction units, 1 MiB of output and 96 nested calls. Zero selects the
default for each limit. Instruction and output budgets reset on the outermost
protected call. Nested calls share the remaining budget. The VM collects
garbage at safe points. `rn_gc(L)` completes a full collection synchronously.
Set `cfg.gc_step` for automatic [incremental collection](gc.md) or call
`rn_gcstep(L, work)` from the host. Stack values, globals and registry
references keep objects reachable.

A second thread may request cancellation with `rn_interrupt(L, true)`.
The next budget check stops execution with `RN_LIMIT`. Pass `false` to
clear the request before resuming. Keep the state alive until the requesting
thread finishes. No other operation supports concurrent access to a state.

The default enables portable JIT compilation. Set `cfg.jit = false` to disable
it or use `rn_setjit(L, enabled)` at runtime. Native compilation on supported
hosts requires `cfg.native_jit = true` with the JIT enabled. `rn_stats(L)`
reports memory usage, collection counts, instructions and JIT activity.

Set `cfg.write` to a function taking `(void *data, const char *bytes, size_t len)`
and `cfg.write_data` to its context. Consume the supplied span during the call,
without re-entering the state. A null writer discards output. Host callbacks
execute with the host process's privileges. Budget their CPU, allocations and
I/O separately and expose only the capabilities the script needs.
