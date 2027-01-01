# Native objects in Rubynho

Use `rn_newuserdata` when Ruby should hold a host object and control its
lifetime. Each value owns an inline, zero-filled byte region charged to the
state's memory limit. A static `rn_UserType` descriptor identifies the payload
and optionally supplies a finalizer. The separate `rn_userdata(L)` accessor
returns the host context supplied in `rn_Config`.

Ruby sees an opaque `Userdata` object. Scripts can hold the object and pass
it to callbacks. Only a host can allocate its payload. Inspection displays
`#<Userdata>` and keeps the bytes and address private.

## C11 example

This host passes a 2D point through Ruby to a native callback. The callback
checks the descriptor and byte count before reading the struct.

```c
#include "rubynho.h"
#include <stdio.h>

typedef struct { double x, y; } Point;
static const rn_UserType point_type = {"Point", NULL};

static int length_squared(rn_State *L) {
    void *bytes;
    if (rn_gettop(L) != 1) return rn_error(L, "expected one point");
    if (!rn_checkpayload(L, 1, &point_type, sizeof(Point), &bytes)) return -1;
    const Point *p = bytes;
    return rn_pushnumber(L, p->x * p->x + p->y * p->y) ? 1 : -1;
}

int main(void) {
    rn_State *L = rn_open();
    if (!L) return 1;
    Point *point = rn_newuserdata(L, sizeof(Point), &point_type);
    if (point) *point = (Point){3, 4};
    bool ok = point && rn_setglobal(L, "$origin")
        && rn_setusermethod(L, &point_type, "length_squared", length_squared)
        && rn_eval(L, "$origin.length_squared") == RN_OK;
    if (ok) printf("%.0f\n", rn_tonumber(L, -1));
    else fprintf(stderr, "%s\n", rn_lasterror(L));
    rn_close(L);
    return ok ? 0 : 1;
}
```

Save the example as `point.c`. These commands build the library and run the
C and C++ examples, which print `25` and `42` respectively.

```sh
make
cc -std=c11 -Iinclude point.c build/librubynho.a -lm -o build/point
./build/point
c++ -std=c++17 -Iinclude examples/userdata.cpp build/librubynho.a -lm -o build/counter
./build/counter
```

## Registering methods per type

`rn_setusermethod(L, &point_type, "length_squared", length_squared)`
makes the method available to every value with that exact descriptor in
this state. A callback receives the object in slot 1 and the explicit
arguments starting at slot 2. A keyword Hash stays last. Check its presence
with `rn_haskeywords`. A method can call Ruby again, clear its visible stack
or collect. The receiver stays rooted until the callback returns.

Names are copied. Registration replaces any previous function for this
descriptor and name. To remove it, pass `NULL` instead of the function.
Removal is also valid inside that callback. It affects future calls,
including sends from already compiled code. An invocation already running
finishes normally. The registration table is charged to the state and
released when its last method is removed or the state closes.

Lookup checks Ruby methods first, then this descriptor, then functions
registered with `rn_register` and built-ins. Removing a typed method can
expose a different implementation with the same name. A Ruby definition
can shadow a typed method. Always enforce host permissions in the
callback. `send`, `public_send` and `respond_to?` use the current
registrations. Saved bytecode contains no callbacks or host pointers.
Register methods on the destination state before running a saved scene.

### Binding a group of methods

`rn_setusermethods` installs a counted array of `rn_UserMethod` entries in
one operation. For example, a host can publish a new method, keep an alias
for older scripts and remove an obsolete name at the same time.

```c
static const rn_UserMethod methods[] = {
    {"length_squared", length_squared},
    {"norm2", length_squared},
    {"legacy_length", NULL}
};
bool ok = rn_setusermethods(L, &point_type, methods,
                            sizeof methods / sizeof methods[0]);
```

The array and its nonempty, NUL-terminated names only need to stay valid
during the call. No sentinel is needed. Passing `NULL` with count zero is
a no-op for a valid type. Entries are applied in order, so the last entry
for a repeated name wins. A null callback removes that name if it exists.
The operation leaves the stack height unchanged.

The state allocates all new names before changing existing registrations.
Allow space for those names and the current table together, even if a
later entry removes a name. Pure replacements and removals need no new
storage. If a name is invalid or an allocation fails, the operation returns
`false`, releases staged records and keeps the old bindings. Check
`rn_status(L)` for `RN_API` or `RN_MEMORY`.

Types often share a method name such as `update`. Each state remembers
one successful lookup that examined at least eight entries for a name
shorter than 64 bytes. A hit checks descriptor identity and the exact
name and charges the same work units as the original lookup. Updating
bindings invalidates this cache. It retains no guest objects.

## Ownership and checks

- `rn_newuserdata(L, size, &type)` pushes a value and returns its address.
  Failure leaves the stack unchanged and returns `NULL`. A zero-byte value
  has a distinct address but no accessible payload bytes.
- Compare descriptors by address. Two descriptors with the same name still
  denote different types. Use one immutable descriptor per layout and keep
  it and its finalizer code alive until every associated state has closed.
- `rn_touserdata` returns `NULL` for a missing or mismatched value.
  `rn_checkuserdata` reports `RN_TYPE` on mismatch and leaves its destination
  untouched. `rn_userdatasize` reports zero for other values as well as empty
  userdata. For a fixed layout, `rn_checkpayload` checks both the descriptor
  and exact byte count, preserving the output pointer on failure.
- The pointer stays stable while the value remains reachable. A stack slot,
  global, Ruby object or [host reference](api.md#keeping-values-across-calls)
  can keep it alive. The collector ignores pointers embedded in raw bytes.
  Charge any external resources separately in the host.

## Attaching Ruby values to native objects

Use `rn_newuserdatauv` when the lifetime of a Ruby object follows a native
object. For example, a point can carry its name in a slot without storing
a pointer to the Ruby string in C.

```c
Point *p = rn_newuserdatauv(L, sizeof *p, &point_type, 1);
if (!p) return -1;
*p = (Point){3, 4};
if (!rn_pushstring(L, "spawn") || !rn_setiuservalue(L, -2, 1)) return -1;
return 1;  /* only the point remains on the callback stack */
```

In a method of this point, `rn_getiuservalue(L, 1, 1)` pushes a copy of
the name. Slots start at 1 and initially contain `nil`. The count is
fixed at allocation, up to 65,535. `rn_uservaluecount` returns zero for
ordinary userdata and for other types. Slot storage counts toward the
state's memory limit.

The setter resolves the index before popping its value. It pops one
value only on success. Both accessors report `RN_INDEX` outside the slot
range and `RN_TYPE` for a missing or non-userdata receiver. Assign `nil`
to release a slot's reference early.

The collector follows these references only from live userdata. Cycles
between userdata and Ruby objects can therefore be reclaimed as a group.
Use `rn_ref` when the host itself needs to keep a value alive independently
of the userdata. Release that handle explicitly with `rn_unref`.

## Finalization and C++17

If a descriptor has a finalizer, Rubynho calls it once with the payload and
its original byte count during reclamation or state shutdown. The storage
belongs to Rubynho. Release only the resources owned by your payload.
Finalizers must return normally, avoid entering the state and avoid relying
on any ordering among collected objects.

[The C++ counter](../examples/userdata.cpp) constructs its object immediately
using placement new, then explicitly runs the destructor in the finalizer.
Use a nonthrowing constructor and destructor. Never let an exception cross a
C callback boundary. Inline storage supports alignment up to `max_align_t`.
Store a managed host pointer for types that require stronger alignment.
