#include "internal.h"
#include <stdio.h>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

static int collect(rn_State *L) {
    rn_gc(L);
    return 0;
}

static void check(rn_State *L, const char *code, rn_Status status, const char *expected) {
    int top = rn_gettop(L);
    rn_Status actual = rn_eval(L, code);
    if (actual != status)
        fprintf(stderr, "%s: status %d, expected %d (%s)\n", code, actual, status, rn_lasterror(L));
    assert(actual == status);
    if (actual == RN_OK) {
        size_t n;
        rn_gc(L);
        const char *text = rn_tolstring(L, -1, &n);
        if (!text || strlen(expected) != n || memcmp(text, expected, n))
            fprintf(stderr, "%s: expected %s, got %s\n", code, expected, text ? text : "nil");
        assert(text && strlen(expected) == n && !memcmp(text, expected, n));
        assert(rn_pop(L, 1));
    } else rn_clearerror(L);
    assert(rn_gettop(L) == top);
}

static void edits(rn_State *L) {
    check(L, "s='abc'; t=s; s.bytesplice(0..0,s,1..2); collect(); t", RN_OK, "bbbc");
    check(L, "s=''; s.append_as_bytes(195); s.length; s.append_as_bytes(169); "
             "[s.length,s.valid_encoding?,s.sum].join(',')", RN_OK, "1,true,364");
    check(L, "s=''; s << 'ABC'; s.append_as_bytes(0,s,s); s.bytes.join(',')", RN_OK,
             "65,66,67,0,65,66,67,65,66,67");
    check(L, "s='ABC'; s.bytesplice(0,3,'é'); collect(); "
             "s.bytesplice(0,2,'xy'); s << 'Z'; [s.length,s].join", RN_OK, "3xyZ");
    check(L, "s='old'; h={s=>2}; s.bytesplice(0,3,'new'); "
             "[h['old'],h[s].nil?,s=='new'].join(',')", RN_OK, "2,true,true");
    check(L, "s='abc'; s.bytesplice(1,9223372036854775807,'x')", RN_OK, "ax");
    check(L, "s=''; s.append_as_bytes(2**100+7,-(2**100)-2); s.setbyte(-1,2**100+11); "
             "s.bytes.join(',')", RN_OK, "7,11");
    check(L, "s='é'; s.bytesplice(1..2,'é',8..9)", RN_RANGE, NULL);
    check(L, "s='é'; s.bytesplice(0..0,'x')", RN_INDEX, NULL);
    check(L, "s='x'; s.bytesplice(0,1,'x',-2,0)", RN_INDEX, NULL);
    check(L, "s='x'; s.bytesplice(0,1,'x',0,-1)", RN_INDEX, NULL);
    check(L, "s='x'; s.bytesplice(0,1,'x',0)", RN_ARGUMENT, NULL);
    check(L, "'x'.bytesplice(-9223372036854775808,1,'')", RN_INDEX, NULL);
    check(L, "'x'.bytesplice(0,1,23)", RN_TYPE, NULL);
    check(L, "'x'.byterindex('x',2**80)", RN_RANGE, NULL);
    check(L, "'x'.byteindex(2)", RN_TYPE, NULL);
    check(L, "'x'.byteindex('x',0,1)", RN_ARGUMENT, NULL);
    check(L, "'x'.sum(2**40)", RN_RANGE, NULL);
    check(L, "'x'.sum(1,2)", RN_ARGUMENT, NULL);
    check(L, "$text='x'; $text.append_as_bytes(10,nil)", RN_TYPE, NULL);
    check(L, "$text", RN_OK, "x");
    check(L, "$text.each_char { $text.bytesplice(0,1,'!') }", RN_RUNTIME, NULL);
    check(L, "$text.bytesplice(0,1,'!')", RN_OK, "!");
}

static void callbacks(rn_State *L) {
    check(L, "class Key; def to_str; $s.replace('!new!'); collect(); '!'; end; "
             "def to_int; collect(); 1; end; end; "
             "$s='?'; $s.byteindex(Key.new,Key.new).to_s", RN_OK, "4");
    check(L, "$s='?'; $s.delete_prefix!(Key.new); $s", RN_OK, "new!");
    check(L, "$s='?'; $s.delete_suffix!(Key.new); $s", RN_OK, "!new");
    check(L, "$s='?'; $s.bytesplice(1,Key.new,Key.new)", RN_OK, "!!ew!");
    check(L, "class Shrink; def to_str; $s.clear; collect(); 'x'; end; end; "
             "$s='abcdef'; $s.bytesplice(3..4, Shrink.new)", RN_RANGE, NULL);
    check(L, "$s", RN_OK, "");
    check(L, "class Invalid; def to_str; 1; end; def to_int; 2.3; end; end; "
             "'a'.byteindex(Invalid.new)", RN_TYPE, NULL);
    check(L, "'a'.getbyte(Invalid.new)", RN_TYPE, NULL);
}

static void limited(rn_State *L) {
    Value s = rn_str(L, "edge", 4), t = rn_str(L, "x", 1), out;
    String *name = rn_string(L, "bytesplice", 10);
    assert(name && rn_push(L, rn_obj(RN_STRING, name)) && rn_push(L, s) && rn_push(L, t));
    rn_gc(L);
    Value args[] = {rn_int(1), rn_int(1), t};
    size_t bytes = L->config.memory_limit;
    uint64_t work = L->remaining;
    L->config.memory_limit = L->stats.memory_used;
    L->remaining = 3;
    assert(!rn_string_method(L, s, name, 3, args, rn_nil(), &out));
    assert(rn_status(L) == RN_LIMIT && rn_name_is(s.as.str, "edge"));
    rn_clearerror(L);
    args[1] = rn_int(0);
    L->remaining = 5;
    assert(!rn_string_method(L, s, name, 3, args, rn_nil(), &out));
    assert(rn_status(L) == RN_MEMORY && rn_name_is(s.as.str, "edge"));
    rn_clearerror(L);
    args[1] = rn_int(1);
    L->remaining = 4;
    assert(rn_string_method(L, s, name, 3, args, rn_nil(), &out));
    assert(out.as.str == s.as.str && rn_name_is(out.as.str, "exge"));
    assert(s.as.str->hash == rn_string_hash("exge", 4) && !L->remaining);
    L->config.memory_limit = bytes;
    L->remaining = work;
    assert(rn_settop(L, 0));
}

int main(void) {
    rn_Config cfg = rn_default_config();
    cfg.gc_step = 1;
    rn_State *L = rn_newstate(&cfg);
    assert(L && rn_register(L, "collect", collect));
    edits(L);
    callbacks(L);
    limited(L);
    rn_close(L);
    return 0;
}
