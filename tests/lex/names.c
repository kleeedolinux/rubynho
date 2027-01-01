#include "lex/lex.h"
#include "rubynho.h"
#include <assert.h>
#include <string.h>

int main(void)
{
    static const char *const names[] = {
        "", "x", "X", "9x", "_", "_9", "ä", "xä", "⭐2", "a b", "x?", "@foo",
        "foo!", "a:b", "x::y", "bad=", "END", "if", "\xc1", "\xc2", "\xef\x80",
        "\xed\xa0\x80", "\xf4\x90\x80\x80", "foo\xff"
    };
    for (size_t i = 0; i < sizeof names / sizeof *names; ++i) {
        const char *s = names[i];
        size_t len = strlen(s);
        char spelling[64] = "@";
        assert(len < sizeof spelling - 1);
        memcpy(spelling + 1, s, len);
        Lexer l;
        lex_init(&l, spelling, len + 1);
        Token t = lex_next(&l);
        bool valid = len && lex_identifier_length(s, len) == len;
        assert(valid == (t.kind == TK_IVAR && t.len == len + 1));
    }
    assert(lex_identifier_length("Point::Line", 11) == 5);
    assert(lex_identifier_length("foo\0bar", 7) == 3);
    rn_State *L = rn_open();
    assert(L);
    assert(rn_eval(L, "class Node; attr_accessor :x; end; n=Node.new; "
                      "n.instance_variable_set('@x', 2); Node.const_set('END', 40); "
                      "Object.const_get('Node::END') + n.x") == RN_OK);
    assert(rn_tointeger(L, -1) == 42);
    assert(rn_eval(L, "Object.const_get('Node::END?')") == RN_NAME);
    assert(rn_eval(L, "Node.attr_reader('')") == RN_NAME);
    assert(rn_eval(L, "Node.new.instance_variable_get('@@x')") == RN_NAME);
    assert(rn_eval(L, "Node.new.instance_variable_get(\"@a\\x00b\")") == RN_NAME);
    rn_close(L);
    return 0;
}
