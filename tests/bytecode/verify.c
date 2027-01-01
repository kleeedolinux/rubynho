#include "bytecode/format.h"
#include <assert.h>

/* Exercise the verifier directly, so wire-format checks cannot hide a
 * missing operand, stack, or control-flow check. */
static Function *compile(rn_State *L, const char *source) {
    Function *fn = rn_compile(L, source, strlen(source), "verify");
    assert(fn && rn_verify_bytecode(L, fn));
    return fn;
}

static void rejected(rn_State *L, const Function *fn) {
    size_t used = L->stats.memory_used;
    assert(!rn_verify_bytecode(L, fn));
    assert(rn_status(L) == RN_BYTECODE && L->stats.memory_used == used);
    rn_clearerror(L);
}

static void instructions(rn_State *L) {
    Function fn = *compile(L, "1");
    Insn code[] = {{.op=OP_NIL}, {.op=OP_RETURN}};
    fn.code = code;
    fn.count = 2;
    fn.locals = 1;
    assert(rn_verify_bytecode(L, &fn));
    static const Insn bad[] = {
        {.op=255}, {.op=OP_TRUE, .flags=1}, {.op=OP_SELF, .a=1},
        {.op=OP_NIL, .b=1}, {.op=OP_CONST, .a=1}, {.op=OP_GET_GLOBAL},
        {.op=OP_GET_LOCAL, .a=1}, {.op=OP_SET_LOCAL, .b=1},
        {.op=OP_CLASS}, {.op=OP_DEF}, {.op=OP_CLOSURE},
        {.op=OP_JUMP, .a=2}, {.op=OP_JUMP, .a=1, .b=1},
        {.op=OP_JUMP_ARG_GIVEN, .a=1}, {.op=OP_MARK_STACK, .a=UINT32_MAX},
        {.op=OP_POP}, {.op=OP_SWAP}, {.op=OP_DUP_N, .a=UINT32_MAX},
        {.op=OP_HASH, .a=UINT32_MAX}, {.op=OP_ARRAY, .a=1},
        {.op=OP_END_TRY}, {.op=OP_TRY, .a=1}, {.op=OP_TRY, .a=UINT32_MAX},
        {.op=OP_SUPER, .a=1, .b=1}, {.op=OP_YIELD, .flags=2},
        {.op=OP_BREAK}, {.op=OP_NEXT}
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        code[0] = bad[i];
        rejected(L, &fn);
    }
    code[0] = (Insn){.op=OP_TRUE};
    code[1] = (Insn){.op=OP_TRUE};
    rejected(L, &fn); /* falls off the end */
    code[1] = (Insn){.op=OP_RETURN};
    Value constant = rn_obj(RN_ENV, fn.source);
    fn.constants = &constant;
    rejected(L, &fn); /* invalid tags matter even in unused pool entries */
    constant = rn_symbol(L, "a", 1);
    code[1] = (Insn){.op=OP_SEND, .flags=1};
    rejected(L, &fn);
    code[1] = (Insn){.op=OP_SEND, .flags=2, .b=2};
    rejected(L, &fn);
}

static void flow(rn_State *L) {
    Function fn = *compile(L, "nil");
    Insn code[] = {{.op=OP_TRUE}, {.op=OP_JUMP_FALSE, .a=3},
                   {.op=OP_NIL}, {.op=OP_NIL}, {.op=OP_RETURN}};
    fn.code = code;
    fn.count = 5;
    rejected(L, &fn); /* inconsistent join */
    code[0] = (Insn){.op=OP_TRY, .a=4};
    code[1] = (Insn){.op=OP_NIL};
    code[2] = (Insn){.op=OP_END_TRY};
    code[3] = (Insn){.op=OP_JUMP, .a=4};
    assert(rn_verify_bytecode(L, &fn));
    code[3].a = 1;
    rejected(L, &fn); /* jumping into a protected region */
    code[3].a = 4;
    code[0].flags = 1;
    rejected(L, &fn); /* ensure without a matching resume */
    code[0] = (Insn){.op=OP_JUMP, .a=2};
    code[1] = (Insn){.op=OP_MARK_STACK};
    code[2] = (Insn){.op=OP_NIL};
    code[3] = (Insn){.op=OP_JUMP, .a=4, .b=1, .flags=2};
    fn.locals = 1;
    rejected(L, &fn); /* mark bypassed */
    code[0] = (Insn){.op=OP_JUMP, .a=1};
    assert(rn_verify_bytecode(L, &fn));
    code[2] = (Insn){.op=OP_GET_LOCAL};
    rejected(L, &fn); /* private mark slot */
}

static void functions(rn_State *L) {
    Function *fn = compile(L, "def f(x = 1, *args, last, k: 3); x; end");
    Function *f = fn->constants[0].as.fn;
    assert(f->code[0].op == OP_JUMP_ARG_GIVEN);
    ++f->code[0].b;
    rejected(L, fn);
    --f->code[0].b;
    f->post_count = f->arity;
    rejected(L, fn);
    f->post_count = 1;
    f->reject_keywords = true;
    rejected(L, fn);
    f->reject_keywords = false;
    assert(rn_verify_bytecode(L, fn));
    fn->code[0].op = OP_CONST;
    rejected(L, fn); /* never expose a Function as a guest literal */
    fn->code[0].op = OP_NIL;
    rejected(L, fn); /* orphaned child */

    fn = compile(L, "x = 1; -> { x }");
    assert(fn->captures && fn->constants[1].type == RN_FUNCTION);
    f = fn->constants[1].as.fn;
    assert(f->code[0].op == OP_GET_LOCAL);
    ++f->code[0].a;
    rejected(L, fn);
    --f->code[0].a;
    ++f->code[0].b;
    rejected(L, fn);
    --f->code[0].b;
    fn->captures = false;
    rejected(L, fn);

    compile(L, "class C; def f(x); [1].each { return x }; ensure; @ok = true; end; end");
    compile(L, "while true; begin; next if false; break; ensure; 1; end; end");
    compile(L, "begin; return 42; rescue; retry; ensure; 1; end");
}

static void pattern_operands(rn_State *L) {
    Function *f = compile(L, "item in {x:, y:}");
    size_t pc = 0;
    while (pc < f->count && f->code[pc].op != OP_DECONSTRUCT) ++pc;
    assert(pc < f->count);
    Insn original = f->code[pc];
    assert(original.flags == RN_PATTERN_KEYS && original.b == 2);
    f->code[pc].a = UINT32_MAX;
    rejected(L, f);
    f->code[pc] = original;
    f->code[pc].b = UINT16_MAX;
    rejected(L, f);
    f->code[pc] = original;
    f->code[pc].flags = RN_PATTERN_HASH;
    rejected(L, f);
    f->code[pc].b = 0;
    f->code[pc].flags = RN_PATTERN_ARRAY;
    rejected(L, f);
    f->code[pc].flags = 255;
    rejected(L, f);
    f->code[pc] = original;
    Value *key = &f->constants[original.a + 1], saved = *key;
    *key = rn_int(42);
    rejected(L, f);
    *key = saved;
    assert(rn_verify_bytecode(L, f));
    compile(L, "case [1, 2]; in [*, 2, *xs]; xs; else; nil; end");
    f = compile(L, "[{}] => [{y:}]");
    pc = 0;
    while (pc < f->count && f->code[pc].op != OP_PATTERN_KEY) ++pc;
    assert(pc < f->count && f->code[pc].b == 4);
    f->code[pc].b = 3;
    rejected(L, f);
    f->code[pc].b = 6;
    rejected(L, f);
    f->code[pc].b = 4;
    f->code[pc].a = UINT32_MAX;
    rejected(L, f);
}

static void workspace(void) {
    enum { COUNT = 4096 };
    static Insn code[COUNT];
    rn_State *L = rn_open();
    assert(L);
    Function fn = *compile(L, "nil");
    fn.count = fn.capacity = COUNT;
    fn.const_count = fn.const_capacity = fn.locals = 0;
    fn.code = code;
    for (size_t i = 0; i < COUNT; i += 2) {
        code[i] = (Insn){.op=OP_NIL};
        code[i + 1] = (Insn){.op=OP_POP};
    }
    code[COUNT - 1].op = OP_RETURN;
    size_t base = rn_stats(L).memory_used;
    L->config.memory_limit = base + COUNT * 8;
    assert(rn_verify_bytecode(L, &fn) && rn_stats(L).memory_used == base);
    code[1].op = OP_END_TRY;
    rejected(L, &fn);
    code[1].flags = 1;
    rejected(L, &fn);
    /* Reserve region metadata only when a handler exists. */
    code[0] = (Insn){.op=OP_TRY, .a=4};
    code[1] = (Insn){.op=OP_NIL};
    code[2] = (Insn){.op=OP_END_TRY};
    code[3] = (Insn){.op=OP_JUMP, .a=4};
    code[4] = (Insn){.op=OP_POP};
    code[5] = (Insn){.op=OP_JUMP, .a=6};
    assert(!rn_verify_bytecode(L, &fn) && rn_status(L) == RN_MEMORY);
    rn_clearerror(L);
    L->config.memory_limit = base + COUNT * 20;
    assert(rn_verify_bytecode(L, &fn) && rn_stats(L).memory_used == base);
    rn_close(L);
}

int main(void) {
    workspace();
    rn_State *L = rn_open();
    assert(L);
    instructions(L);
    flow(L);
    functions(L);
    pattern_operands(L);
    Function *fn = compile(L, "1 + 2");
    size_t used = L->stats.memory_used;
    L->remaining = 0;
    assert(!rn_verify_bytecode(L, fn) && rn_status(L) == RN_LIMIT);
    rn_clearerror(L);
    L->remaining = 10000;
    L->config.memory_limit = used;
    assert(!rn_verify_bytecode(L, fn) && rn_status(L) == RN_MEMORY);
    assert(used == L->stats.memory_used);
    rn_close(L);
    return 0;
}
