#include "rubynho.h"
#include <assert.h>
#include <string.h>

static void expect(rn_State *L, const char *source, const char *text)
{
    assert(rn_eval(L, source) == RN_OK);
    size_t n;
    const char *s = rn_tolstring(L, -1, &n);
    assert(s && n == strlen(text) && !memcmp(s, text, n));
    assert(rn_pop(L, 1));
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    expect(L, "'é:a::'.split(':', -1).join('|')", "é|a||");
    expect(L, "'é:a::'.split(':').join('|')", "é|a");
    expect(L, "'🍵é'.chars.reverse.join", "é🍵");
    expect(L, "'🍵é'.index('é').to_s", "1");
    expect(L, "'%d %s %.2f %#x' % [42, 'x', 3.14, 255]", "42 x 3.14 0xff");
    expect(L, "'--a--'.strip('-').tr('a-z','A-Z')", "A");
    expect(L, "'banana'.gsub('a') { |c| c.upcase }", "bAnAnA");
    expect(L, "'aa'.gsub('a') { |c| c << '!' }", "a!a");
    expect(L, "'a:b'.split(':') { |s| break s }", "a");
    expect(L, "'x'.each_char { |c| break c }", "x");
    expect(L, "'ab'.each_char.next", "a");
    expect(L, "('a' * 10000).gsub('a') { |x| x.upcase }.size.to_s", "10000");
    expect(L, "s='x'; t=s; s.concat(s, s, 233); t", "xxxé");
    expect(L, "s='red'; h={s=>7}; s << 'dish'; h.keys[0] + s", "redreddish");
    expect(L, "s='key'; k=s.to_sym; s.clear; t=k.to_s; t << '!'; k.to_s", "key");
    expect(L, "s=' --test-- '; s.strip!; s.strip!('-'); s.upcase!; s", "TEST");
    expect(L, "s='a'; t=s.strip; t << 'b'; s", "a");
    expect(L, "s='a'; s << 'b'; s.gsub!('b') { |c| c.upcase }; s", "aB");
    expect(L, "s='héllo'; s[1]='a'; s", "hallo");
    expect(L, "s='🍵hi'; s[1..2]='ok'; s", "🍵ok");
    expect(L, "s='abc'; s[0, 2]=s; s", "abcc");
    expect(L, "s='hi'; s.prepend('a','b').insert(-1, '!'); s", "abhi!");
    expect(L, "s='héllo'; t=s.slice!(1, 2); t + s", "élhlo");
    expect(L, "s='xyz'; s << 'a'; s.setbyte(-1, 98); s", "xyzb");
    expect(L, "s=''; 10000.times { s << 'x' }; s.bytesize.to_s", "10000");
    expect(L, "begin; 'x'.freeze << 'y'; rescue FrozenError; 'frozen'; end", "frozen");
    /* Mutating a borrowed span is rejected, and unwinding releases its lock. */
    expect(L, "s='x'; begin; s.each_char { s.clear }; rescue RuntimeError; s << 'y'; end", "xy");
    rn_close(L);

    rn_Config cfg = rn_default_config();
    cfg.instruction_limit = 500;
    L = rn_newstate(&cfg);
    assert(L);
    assert(rn_eval(L, "('a' * 200).include?('a' * 20 + 'b')") == RN_LIMIT);
    rn_clearerror(L);
    expect(L, "'recovered'.upcase", "RECOVERED");
    rn_close(L);
    return 0;
}
