#include "object.h"
#include "../lex/lex.h"

/* A reader and its writer share one immutable "@name". Their tags identify
 * the operation to obj_invoke without creating a function or closure. */
static bool add_attribute(rn_State *L, Class *owner, Value arg,
                          bool reader, bool writer, Array *names)
{
    if (!rn_isstr(arg)) return rn_fail(L, RN_TYPE, "expected a symbol or string");
    String *key = arg.as.str;
    if (!rn_charge(L, key->len + 1)) return false;
    if (arg.type == RN_STRING) {
        key = rn_string(L, key->data, key->len);
        if (!key) return false;
    }
    String *ivar = rn_string_new(L, key->len + 1);
    if (!ivar) return false;
    ivar->data[0] = '@';
    memcpy(ivar->data + 1, key->data, key->len);
    Lexer lexer;
    lex_init(&lexer, ivar->data, ivar->len);
    Token token = lex_next(&lexer);
    if (token.kind != TK_IVAR || token.len != ivar->len)
        return rn_fail(L, RN_NAME, "invalid attribute name");
    rn_string_seal(ivar);

    if (!owner->methods) {
        owner->methods = rn_hash(L);
        if (!owner->methods) return false;
    }
    if (reader) {
        if (!rn_table_set(L, owner->methods, key, rn_obj(RN_SYMBOL, ivar)) ||
            !rn_array_push(L, names, rn_obj(RN_SYMBOL, key))) return false;
    }
    if (writer) {
        String *setter = rn_string_new(L, key->len + 1);
        if (!setter) return false;
        memcpy(setter->data, key->data, key->len);
        setter->data[key->len] = '=';
        rn_string_seal(setter);
        if (!rn_table_set(L, owner->methods, setter, rn_obj(RN_STRING, ivar)) ||
            !rn_array_push(L, names, rn_obj(RN_SYMBOL, setter))) return false;
    }
    return true;
}

bool obj_accessor_method(RN_METHOD_ARGS)
{
    (void)block;
    if (recv.type != RN_CLASS) return false;
    bool both = rn_name_is(name, "attr_accessor");
    bool reader = both || rn_name_is(name, "attr_reader");
    bool writer = both || rn_name_is(name, "attr_writer");
    if (rn_name_is(name, "attr")) {
        reader = true;
        if (argc == 2 && argv[1].type == RN_BOOL) {
            writer = argv[1].as.boolean;
            argc = 1;
        }
    }
    if (!reader && !writer) return false;

    Array *names = rn_array(L, (size_t)argc * (reader && writer ? 2u : 1u));
    if (!names) return false;
    for (int i = 0; i < argc; ++i) {
        if (!add_attribute(L, recv.as.klass, argv[i], reader, writer, names))
            return false;
    }
    *out = rn_obj(RN_ARRAY, names);
    return true;
}
