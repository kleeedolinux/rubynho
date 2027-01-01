#include "rubynho.h"
#include <assert.h>
#include <stdio.h>

static int collect_now(rn_State *L)
{
    rn_gc(L);
    return 0;
}

static int advance_gc(rn_State *L)
{
    rn_gcstep(L, 2);
    return 0;
}

static void check(rn_State *L, const char *script)
{
    rn_Status rc = rn_eval(L, script);
    if (rc != RN_OK || rn_type(L, -1) != RN_BOOL || !rn_toboolean(L, -1)) {
        fprintf(stderr, "failed %s (%s)\n", script, rn_lasterror(L));
        assert(0);
    }
    assert(rn_gettop(L) == 1 && rn_pop(L, 1));
    rn_gc(L);
}

int main(void)
{
    rn_Config config = rn_default_config();
    config.memory_limit = 128 * 1024;
    config.instruction_limit = 500000;
    rn_State *L = rn_newstate(&config);
    assert(L && rn_register(L, "collect_now", collect_now));
    assert(rn_register(L, "advance_gc", advance_gc));
    check(L, "s='aa'; a=[]; same=s.upto('ac') { |v| collect_now(); a << (v << '!') }; "
             "same.equal?(s) && s == 'aa' && a == ['aa!', 'ab!', 'ac!']");
    check(L, "e='aa'.upto('ab'); x=e.peek; collect_now(); x << '!'; "
             "e.next.equal?(x) && e.next == 'ab' && e.rewind.next == 'aa'");
    check(L, "e='y9'.upto('z1'); e.next; e.next; e.next; "
             "begin; e.next; rescue StopIteration; e.rewind.next == 'y9'; end");
    check(L, "e='00'.upto('04').each_cons(2); pair=e.next; pair.clear; collect_now(); "
             "e.peek == ['01','02'] && e.next == ['01','02'] && e.next == ['02','03']");
    check(L, "e='00'.upto('04').each_slice(2); e.next; collect_now(); "
             "e.next == ['02','03'] && e.next == ['04']");
    check(L, "e='000'.upto('999'); i=0; while i<400; advance_gc(); e.peek; "
             "advance_gc(); e.next; i+=1; end; collect_now(); e.next == '400'");
    check(L, "s='aa'; z='ad'; e=s.upto(z); s.replace('ab'); "
             "e.to_a == ['ab','ac','ad'] && e.next == 'ab'");
    check(L, "e='aa'.upto('ad'); a=[]; e.each { |v| a << e.next; collect_now() }; "
             "a == ['aa','ab','ac','ad']");
    check(L, "class EndPoint; def to_str; collect_now(); 'ac'; end; end; "
             "'aa'.upto(EndPoint.new).map { |s| collect_now(); s } == ['aa','ab','ac']");
    check(L, "r='az'.upto('bg') { |v| break v if v == 'bb' }; r == 'bb'");
    check(L, "'0'.upto('9'*1000).take(2) == ['0','1']");
    check(L, "'000000'.upto('010000').count == 10001");
    check(L, "('000000'...'010000').last(3) == ['009997','009998','009999']");
    check(L, "('000000'..'010000').include?('010000')");
    check(L, "e='aa'.upto('ad').reverse_each; e.next; collect_now(); "
             "e.next == 'ac' && e.rewind.peek == 'ad'");
    assert(rn_eval(L, "'a'.upto") == RN_ARGUMENT);
    assert(rn_eval(L, "'a'.upto('z', true, false)") == RN_ARGUMENT);
    assert(rn_eval(L, "'a'.upto(3) { |s| s }") == RN_TYPE);
    assert(rn_eval(L, "'0'.upto('1000000').count") == RN_LIMIT);
    assert(rn_gettop(L) == 0);
    rn_gc(L);
    assert(rn_eval(L, "'0'.upto('1000000').to_a") == RN_MEMORY);
    assert(rn_gettop(L) == 0 && rn_stats(L).peak_memory <= config.memory_limit);
    rn_gc(L);
    check(L, "'a'.upto('c',true).to_a == ['a','b']");
    rn_close(L);
    return 0;
}
