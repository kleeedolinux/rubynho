#ifndef RN_BYTECODE_H
#define RN_BYTECODE_H
#include <stdint.h>
#include <stddef.h>
/* Stack machine. a = constant pool index for named operations, absolute
 * instruction offset for branches. Assignment leaves the assigned value.
 * Conditions pop. b = lexical depth for locals, argc for sends.
 *
 * Flags belong to individual instructions. Masks are decimal below.
 * Variable loads use 2 for a defined? probe. IVAR uses 1 for @@ names.
 * GET_CONST and class variable loads with b=1 allow a missing name.
 * CASE_EQ uses 1 to require a rescue class or module on the left.
 * JUMP with b>0 restores the operand depth in locals[b-1]. Mask 2 keeps
 * the break value above the restored stack. Mask 1 identifies redo.
 * SEND uses 1 to return a setter's last argument. SEND, SUPER and YIELD
 * use 2 for a packed array of arguments and 8 for a final keyword
 * argument. SUPER uses 4 for a block.
 * TRY with 1 protects an ensure body against nonlocal block exits.
 * END_TRY with 1 resumes a suspended exit after the ensure body. */
typedef enum {
    OP_NIL, OP_TRUE, OP_FALSE, OP_SELF, OP_CONST, OP_POP, OP_DUP, OP_SWAP,
    OP_GET_LOCAL, OP_SET_LOCAL, OP_GET_GLOBAL, OP_SET_GLOBAL,
    OP_GET_IVAR, OP_SET_IVAR, OP_GET_CONST, OP_SET_CONST,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_POW, OP_NEG, OP_NOT, OP_BNOT,
    OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE, OP_CMP, OP_CASE_EQ,
    OP_AND, OP_OR, OP_XOR, OP_SHL, OP_SHR, /* bitwise */
    OP_JUMP, OP_JUMP_FALSE, OP_JUMP_TRUE,
    OP_ARRAY, OP_HASH, OP_RANGE, /* a=count (pairs for hash) or exclude_end flag */
    OP_CLOSURE, /* a = Function constant -> proc capturing self and env */
    OP_SEND, OP_SEND_BLOCK, /* receiver, args, [block] -> result */
    OP_YIELD, /* a = argc */
    OP_DEF, /* a = Function constant; b = 1 consumes singleton receiver */
    OP_CLASS, /* [owner], superclass or nil. a = body, b = 1 for module.
               * Flag masks 1 for scoped owner and 2 for explicit superclass. */
    OP_RETURN, /* top of stack -> result. Flag 1 returns b scopes out. */
    OP_TRY, OP_END_TRY, /* a = rescue pc; error pushes exception */
    OP_BREAK, OP_NEXT,
    OP_SUPER, /* a = argc, b = 1 for implicit argument forwarding */
    OP_JUMP_ARG_GIVEN, /* b = parameter slot */
    OP_DUP_N, /* duplicate top a values */
    OP_GET_SCOPED_CONST, OP_GET_BLOCK,
    OP_MARK_STACK, /* store operand depth in locals[a] */
    OP_DECONSTRUCT, /* a = protocol symbol, followed by b symbol keys */
    OP_PATTERN_KEY /* a = missing key symbol, b = root distance from condition */
} Op;
enum { RN_CALL_KEYWORDS = 8 };
enum { RN_PATTERN_ARRAY, RN_PATTERN_HASH, RN_PATTERN_KEYS };
typedef struct {
    uint8_t op;
    uint8_t flags;
    uint16_t b;
    uint32_t a;
    uint32_t line;
} Insn;
#endif
