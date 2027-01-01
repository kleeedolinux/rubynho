# Rubynho bytecode

Use bytecode to compile Ruby once and load it into fresh Rubynho states. An
image contains instructions, source locations, names and literal constants.
Loading requires no source text or parser. Executing the loaded function
defines its classes and methods in the receiving state.

**Load only trusted images from a compatible build.** Treat them as executable
code. The checksum detects accidental corruption and provides no authentication.
The loader checks the format, lengths, function nesting and bytecode structure.
These checks cannot establish the origin or behavior of a program.

## Embedding

Compile with `rn_loadbuffer` or `rn_loadstring`. A successful load leaves one
compiled function on the stack. `rn_dump` accepts its stack index, including
negative indices, and preserves the stack. A file writer can use standard C.

```c
#include <stdio.h>
#include "rubynho.h"

static bool write_chunk(void *file, const void *bytes, size_t len)
{
    return fwrite(bytes, 1, len, file) == len;
}

bool compile_to(rn_State *L, const char *source, FILE *file)
{
    if (rn_loadstring(L, source) != RN_OK) return false;
    bool ok = rn_dump(L, -1, write_chunk, file);
    rn_pop(L, 1);
    return ok;
}
```

Open the file in binary mode, check the final flush and close results, and
discard any partial output after failure. The writer can be called repeatedly.
It borrows each span only for the duration of the call. Return false to
abort. The callback must not reenter its state. Binary output goes directly
to this callback and is separate from the Ruby output quota.

Pass the complete file to `rn_loadbytecode(L, bytes, len)`. On success
it pushes a function and returns `RN_OK`. The input can be released immediately.
Use `rn_pcall(L, 0)` to execute it. An unsuccessful load leaves the stack
unchanged. Inspect `rn_lasterror(L)` before another load or protected call.

The image limit is 64 MiB including framing. Host memory and instruction
budgets apply, and verification needs temporary workspace. A malformed
image reports `RN_BYTECODE`. Exhaustion reports `RN_MEMORY` or `RN_LIMIT`.
Invalid API arguments and a rejected writer callback report `RN_API`.
An attempt to dump a value of the wrong type reports `RN_TYPE`.

## Writing to a fixed buffer

The [game example](../examples/frame.c) compiles a scene into 1 KiB of
host storage. For a function on top of the stack, write the whole image
in one call.

```c
unsigned char bytes[1024];
size_t size;
if (!rn_dumpbuffer(L, -1, RN_BC_COMPACT, bytes, sizeof bytes, &size))
    return false;
/* bytes[0..size) can now be copied or passed to rn_loadbytecode. */
```

Use `rn_dumpbuffer(L, -1, RN_BC_COMPACT, NULL, 0, &size)` for an exact
size query. The query walks the function tree and consumes work. A short
buffer yields `RN_LIMIT` and the required size. Other errors leave the size
untouched. Discard any partial bytes on failure. The buffer and size
output must be separate writable host storage. No callback or extra
allocation proportional to the image is required.

`rn_dumpx(L, index, RN_BC_COMPACT, writer, context)` streams the same bytes
to a callback. Use `RN_BC_V1` with either interface to select the original
format. Existing callers of `rn_dump` keep writing v1.

## Compact version 2

The header version byte at offset 4 is 2. The framing, checksum, constant
tags and function tree have the same meaning as v1. Names, embedded NULs
in strings and every instruction's source line survive a round trip.

- String lengths, limb counts and the six function header fields use
  unsigned LEB128, limited to 32 bits. The flags byte is unchanged.
- Tag 3 maps signed integers to unsigned 64-bit values using ZigZag
  (`0, -1, 1, -2` map to `0, 1, 2, 3`) and writes the result as unsigned
  LEB128. Floats and large integer limbs retain their fixed widths.
- Each instruction starts with a byte containing the opcode in bits 0–5.
  Bit 6 indicates a nonzero A operand. Bit 7 indicates that an extension
  byte follows immediately.
- The extension stores flags in bits 0–3. Bit 4 indicates a nonzero B
  operand. Bit 5 advances the current line by one. Bit 6 specifies an
  absolute line. Bit 7 is reserved. The line starts at 1 in each function
  and carries over when both line bits are clear.
- After the opcode and optional extension, write the indicated fields in
  order A, B, absolute line. They use unsigned LEB128 with bounds of
  32, 16 and 32 bits respectively. Missing operands are zero.

The reader rejects overlong integers, redundant operands or extensions,
conflicting line modes, line increments past the 32-bit limit and absolute
lines that could use either shorter form. Both readers reconstruct the
same in-memory instructions and run the same verifier. On arm64 the
temporary control-flow table takes 8 bytes per instruction and an extra
12 for functions with exception regions. Local variables, constant flags
and checks of nested functions require additional space.

## Version 1 format

All multibyte fields use little-endian order with no padding. Strings are a
32-bit byte length followed by that many bytes. Literal strings can contain
NUL bytes. Function and source names cannot.

1. Eight header bytes, `52 4e 59 42 01 00 00 00`.
2. One source name shared by the entire function tree.
3. One root function record.
4. An unsigned 64-bit FNV-1a checksum over all preceding bytes. No trailing data.

A function starts with its name and a flags byte. Bits zero through five
denote an ordinary block, captured locals, a rest parameter, keyword
parameters, required keywords and keyword rejection. The other bits must
be zero. Six unsigned 32-bit fields follow in order.

| Field | Meaning |
| --- | --- |
| locals | Local slot count |
| arity | Positional parameter slots |
| min_arity | Required positional parameters |
| post_count | Trailing positional parameters |
| count | Instruction count |
| const_count | Constant count |

The instruction stream precedes the constant pool. Each 12-byte instruction
stores opcode and flags as bytes, operand B as a 16-bit integer, operand A
and source line as 32-bit integers. Opcode numbers and operand meanings
follow [the instruction definitions](../src/bytecode.h). Branch targets
are absolute instruction indices within their function.

| Tag | Payload |
| --- | --- |
| 0, 1, 2 | nil, false, true respectively, no payload |
| 3 | Signed 64-bit two's complement integer |
| 4 | IEEE 754 binary64 float, excluding NaNs |
| 5, 6 | String or symbol respectively |
| 7, 8 | Positive or negative large integer. A 32-bit count followed by 32-bit magnitude limbs, least significant first |
| 9 | Nested function record |
| 10 | Receiving state's root Object class, no payload |
| 11 | Shared source name, no payload |
| 12 | Frozen string |

Large integers must use the shortest limb sequence and exceed the signed
64-bit range. The loader reconstructs strings, integer hashes, nested
functions and the root class reference. Machine code, process pointers,
dispatch caches, live closures, globals and registered C functions stay
in their original state. Register required native methods in the target
state before execution. Rebuild images when the format version changes.

Rubynho 0.6.0 keeps the 0.5.0 instruction set. The portable compiler
builds alternating object paths from live call sites after loading.
Field addresses, per-state method Symbols held on the host stack and
iteration cursors are runtime data. A script that calls a new method
such as `String#upto` still needs a runtime that implements that method.

## Pattern instructions added in 0.4.0

The version 1 instruction set now includes `OP_DECONSTRUCT` and
`OP_PATTERN_KEY`. The former names the deconstruction method in operand A.
An ordered key hint occupies the next B symbol constants. Flags select
an array, a complete hash, or a hash with a key hint. The verifier checks
the method, mode, argument count, pool bounds and each key type. Each
execution gets a fresh hint array.

`OP_PATTERN_KEY` names the required key in A and records the distance
from the condition to the original candidate in B. The verifier checks
the available operand height and the VM checks the current hash before
creating a missing-key exception. Older loaders reject unknown opcodes.
Regenerate artifacts for the build embedded in your application.
