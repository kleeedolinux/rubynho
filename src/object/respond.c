#include "object.h"

/* Builtins are C handlers, not Ruby method-table entries. Answer common
 * capability queries without executing any operation on the receiver. */
static bool listed(const String *key, const char *list)
{
    while (*list) {
        const char *end = strchr(list, ' ');
        size_t n = end ? (size_t)(end - list) : strlen(list);
        if (key->len == n && !memcmp(list, key->data, n)) return true;
        if (!end) break;
        list = end + 1;
    }
    return false;
}

static bool known(rn_State *L, Value recv, String *key, bool priv)
{
    if (obj_reflects(recv, key)) return true;
    if (recv.type == RN_ARRAY && rn_name_is(key, "deconstruct")) return true;
    if (recv.type == RN_HASH && rn_name_is(key, "deconstruct_keys")) return true;
    if (listed(key, "class nil? ! itself is_a? kind_of? instance_of? == != === equal? eql? <=> "
                    "to_s inspect respond_to? send public_send __send__ tap then yield_self "
                    "instance_variables instance_variable_get instance_variable_set "
                    "instance_variable_defined?")) return true;
    if (priv && listed(key, "puts print warn p printf format sprintf raise fail loop proc lambda "
                            "block_given? iterator? Array Hash Float Integer String")) return true;
    if ((recv.type == RN_ARRAY || recv.type == RN_HASH || recv.type == RN_RANGE_VALUE ||
         (recv.type == RN_OBJECT && recv.as.instance->klass == L->enumerator_class)) &&
        listed(key, "each map collect inject reduce select reject count find first "
                    "any? all? sum to_a size min max min_by max_by minmax minmax_by "
                    "sort sort_by")) return true;
    if ((recv.type == RN_ARRAY || recv.type == RN_HASH || recv.type == RN_RANGE_VALUE) &&
        rn_name_is(key, "include?")) return true;
    if (rn_isnum(recv) && listed(key, "+ - * / % ** -@ abs round floor ceil truncate step "
                                      "negative? positive? zero? to_f to_i < <= > >=")) return true;
    if (rn_isstr(recv) && listed(key, "length size empty? to_sym intern dup clone [] slice "
                                      "upcase downcase capitalize swapcase casecmp casecmp? "
                                      "succ next start_with? end_with? freeze frozen? < > <= >="))
        return true;
    if ((recv.type == RN_ARRAY || recv.type == RN_HASH) &&
        listed(key, "[] []= length empty? fetch fetch_values dig delete clear dup clone "
                    "assoc rassoc")) return true;
    switch (recv.type) {
    case RN_INTEGER: case RN_BIGINT:
        return listed(key, "times upto downto succ next pred even? odd? bit_length << >> & | ^ ~");
    case RN_FLOAT: return listed(key, "nan? finite? infinite?");
    case RN_NIL: return listed(key, "to_i to_f to_a to_h");
    case RN_STRING:
        return listed(key, "+ * % << to_str to_i to_f bytesize bytes chars split strip reverse "
                           "include? index rindex partition rpartition sub gsub next! succ! upto "
                           "byteindex byterindex bytesplice byteslice append_as_bytes getbyte setbyte "
                           "sum valid_encoding? ascii_only? ord chr each_byte each_char codepoints "
                           "delete_prefix delete_prefix! delete_suffix delete_suffix!");
    case RN_SYMBOL: return listed(key, "name id2name");
    case RN_ARRAY: return listed(key, "push << pop shift unshift join sort reverse last to_ary insert fill rotate rotate!");
    case RN_HASH: return listed(key, "keys values key? has_key? each_key each_value to_h to_hash merge "
                                "compact! replace flatten < <= > >=");
    case RN_RANGE_VALUE: return listed(key, "begin end exclude_end? last cover?");
    case RN_PROC: return listed(key, "call [] yield arity lambda? to_proc");
    case RN_CLASS:
        if (!recv.as.klass->module && listed(key, "new superclass")) return true;
        return listed(key, "name ancestors constants const_get const_set const_defined? include "
                           "include? included_modules attr_reader attr_writer attr_accessor attr "
                           "alias_method undef_method < <= > >=");
    case RN_OBJECT:
        if (recv.as.instance->klass == L->enumerator_class)
            return listed(key, "each next peek rewind size");
        if (listed(key, "matchee key")) return obj_is_a(L, recv, L->pattern_key_error);
        return listed(key, "message exception backtrace set_backtrace") &&
               obj_is_a(L, recv, L->exception_class);
    default: return false;
    }
}

bool obj_response(RN_METHOD_ARGS)
{
    (void)name;
    (void)block;
    if (argc < 1 || argc > 2) return rn_fail(L, RN_ARGUMENT, "expected 1..2 arguments");
    if (!rn_isstr(argv[0])) return rn_fail(L, RN_TYPE, "expected symbol or string");
    String *key = argv[0].as.str;
    bool priv = argc == 2 && rn_truthy(argv[1]);
    Class *owner;
    Value method;
    if (obj_lookup(L, recv, key, &owner, &method)) {
        bool visible = rn_truthy(method);
        if (visible && !priv && obj_method_private(key, method)) {
            Hash *singleton = recv.type == RN_CLASS ? owner->singleton :
                              recv.type == RN_OBJECT ? recv.as.instance->singleton : NULL;
            if (singleton && key->len >= 64 && !rn_charge(L, key->len / 64)) return false;
            visible = rn_truthy(rn_table_get(singleton, key));
        }
        *out = rn_bool(visible);
        return true;
    }
    if (L->status != RN_OK) return false;
    if (recv.type == RN_USERDATA && L->user_methods) {
        if (rn_usermethod(L, recv, key)) {
            *out = rn_bool(true);
            return true;
        }
        if (L->status != RN_OK) return false;
    }
    if (rn_table_get(L->natives, key).type == RN_NATIVE || known(L, recv, key, priv)) {
        *out = rn_bool(true);
        return true;
    }
    if (L->status != RN_OK) return false;
    String *hook = rn_string(L, "respond_to_missing?", 19);
    if (!hook) return false;
    *out = rn_bool(false);
    if (!obj_lookup(L, recv, hook, &owner, &method) || !rn_truthy(method))
        return L->status == RN_OK;
    if (!rn_charge(L, key->len)) return false;
    Value symbol = rn_symbol(L, key->data, key->len);
    if (symbol.type != RN_SYMBOL) return false;
    Value args[] = {symbol, rn_bool(priv)};
    if (!obj_invoke(L, recv, owner, method, 2, args, rn_nil(), out)) return false;
    *out = rn_bool(rn_truthy(*out));
    return true;
}
