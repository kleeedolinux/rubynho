#include "object/object.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

static void check(rn_State *L, const char *source)
{
    assert(rn_eval(L, source) == RN_OK);
    assert(rn_type(L, -1) == RN_BOOL && rn_toboolean(L, -1));
    assert(rn_pop(L, 1));
}

static void budgets(rn_State *L, Value receiver)
{
    String *list = rn_string(L, "instance_methods", 16);
    String *query = rn_string(L, "method_defined?", 15);
    Value missing = rn_symbol(L, "absent", 6), result;
    assert(list && query && missing.type == RN_SYMBOL);
    L->remaining = 1;
    assert(!obj_reflection(L, receiver, list, 0, NULL, rn_nil(), &result));
    assert(rn_status(L) == RN_LIMIT);
    rn_clearerror(L);
    L->remaining = 1;
    assert(!obj_reflection(L, receiver, query, 1, &missing, rn_nil(), &result));
    assert(rn_status(L) == RN_LIMIT);
    rn_clearerror(L);

    L->remaining = L->config.instruction_limit;
    size_t limit = L->config.memory_limit;
    rn_gc(L);
    list = rn_string(L, "instance_methods", 16);
    assert(list);
    L->config.memory_limit = L->stats.memory_used;
    assert(!obj_reflection(L, receiver, list, 0, NULL, rn_nil(), &result));
    assert(rn_status(L) == RN_MEMORY);
    L->config.memory_limit = limit;
    rn_clearerror(L);
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    assert(rn_eval(L,
        "module Layer; def old; 41; end; def shared; 8; end; end; "
        "class Base; def self.build; new; end; def shared; 7; end; end; "
        "class View < Base; include Layer; alias_method :saved, :old; "
        "undef_method :old; def initialize; end; def shared; 9; end; "
        "attr_accessor :tag; end; View") == RN_OK);
    Value view = L->stack[0];
    assert(view.type == RN_CLASS);
    check(L, "View.instance_methods.count(:shared) == 1");
    check(L, "View.public_instance_methods(false).size == 4");
    check(L, "View.undefined_instance_methods == [:old]");
    check(L, "View.private_instance_methods(false) == [:initialize]");
    check(L, "View.method_defined?('saved', false) && !View.method_defined?(:old)");
    check(L, "View.singleton_methods.include?(:build) && View.singleton_methods(false).empty?");
    check(L, "a = View.new; def a.label; 1; end; "
             "a.methods(false) == [:label] && !View.new.methods.include?(:label)");
    check(L, "names = View.instance_methods; names.clear; View.method_defined?(:shared)");
    check(L, "module Layer; def fresh; 42; end; end; "
             "View.method_defined?(:fresh) && !View.method_defined?(:fresh, false)");
    assert(rn_eval(L, "View.instance_method_defined?(:old)") == RN_NAME);
    assert(rn_eval(L, "View.instance_methods(1, 2)") == RN_ARGUMENT);
    assert(rn_eval(L, "View.method_defined?(:old, true, false)") == RN_ARGUMENT);
    assert(rn_eval(L, "View.method_defined?(nil)") == RN_TYPE);
    rn_clearerror(L);
    assert(rn_gettop(L) == 1);
    budgets(L, view);
    rn_gc(L);
    check(L, "View.new.saved == 41 && !View.instance_methods.include?(:old)");
    rn_close(L);
    return 0;
}
