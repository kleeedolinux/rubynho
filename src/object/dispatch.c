#include "object.h"
#include "collections/local.h"

/* Missing names may be mutable strings from #send. Copy to immutable
 * symbol storage before entering guest code and retain all arguments. */
static bool missing(RN_METHOD_ARGS)
{
    if (!rn_name_is(name, "method_missing")) {
        String *key = rn_string(L, "method_missing", 14);
        if (!key) return false;
        Value method;
        Class *owner;
        if (obj_lookup(L, recv, key, &owner, &method) && rn_truthy(method)) {
            size_t top = L->top;
            if ((size_t)argc >= RN_STACK_MAX - top)
                return rn_fail(L, RN_LIMIT, "too many arguments");
            if (!rn_charge(L, name->len + (size_t)argc)) return false;
            Value symbol = rn_symbol(L, name->data, name->len);
            if (symbol.type != RN_SYMBOL) return false;
            Value *args = L->stack + top;
            if (argc) memmove(args + 1, argv, (size_t)argc * sizeof(Value));
            args[0] = symbol;
            L->top += (size_t)argc + 1;
            const Value *saved = L->keyword_slot;
            if (argc && saved == &argv[argc - 1]) L->keyword_slot = &args[argc];
            bool ok = obj_invoke(L, recv, owner, method, argc + 1, args, block, out);
            L->keyword_slot = saved;
            L->top = top;
            return ok;
        }
        if (L->status != RN_OK) return false;
    }
    return rn_fail(L, RN_NAME, "undefined method '%.200s' for %.120s",
                   name->data, rn_class_of(L, recv)->name->data);
}

static bool basic(RN_METHOD_ARGS)
{
    bool inspect = rn_name_is(name, "inspect");
    if (inspect || rn_name_is(name, "to_s")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        if (!inspect && recv.type == RN_NIL) *out = rn_str(L, "", 0);
        else *out = rn_obj(RN_STRING, rn_format(L, recv, inspect));
        return out->type == RN_STRING;
    }
    if (rn_name_is(name, "send") || rn_name_is(name, "__send__") ||
        rn_name_is(name, "public_send")) {
        if (!argc) return rn_fail(L, RN_ARGUMENT, "missing method name");
        if (!rn_isstr(argv[0])) return rn_fail(L, RN_TYPE, "expected symbol or string");
        if (argv[0].type == RN_SYMBOL)
            return rn_send(L, recv, argv[0].as.str, argc - 1, argv + 1, block, out);
        /* Callbacks may mutate a String supplied to #send. Preserve the
         * original name while native handlers and blocks are running. */
        String *s = argv[0].as.str;
        if (!rn_charge(L, s->len)) return false;
        Value key = rn_symbol(L, s->data, s->len);
        if (key.type != RN_SYMBOL || !rn_push(L, key)) return false;
        bool ok = rn_send(L, recv, key.as.str, argc - 1, argv + 1, block, out);
        --L->top;
        return ok;
    }
    bool instance = rn_name_is(name, "instance_of?");
    if (instance || rn_name_is(name, "is_a?") || rn_name_is(name, "kind_of?")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        if (argv[0].type != RN_CLASS) return rn_fail(L, RN_TYPE, "expected class or module");
        Class *klass = argv[0].as.klass;
        *out = rn_bool(instance ? rn_class_of(L, recv) == klass : obj_is_a(L, recv, klass));
        return L->status == RN_OK;
    }
    if (rn_name_is(name, "==") || rn_name_is(name, "!=") || rn_name_is(name, "===") ||
        rn_name_is(name, "<=>") || rn_name_is(name, "equal?") || rn_name_is(name, "eql?")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        bool equal;
        Value b = argv[0];
        if (rn_name_is(name, "equal?") && recv.type >= RN_STRING && recv.type != RN_SYMBOL)
            equal = recv.type == b.type && (recv.type == RN_NATIVE ?
                recv.as.native == b.as.native : recv.as.obj == b.as.obj);
        else if (rn_name_is(name, "eql?") || rn_name_is(name, "equal?")) {
            if (!col_eql_budget(L, recv, b, &equal)) return false;
        } else if (!col_equal_budget(L, recv, b, &equal)) return false;
        if (rn_name_is(name, "<=>")) *out = equal ? rn_int(0) : rn_nil();
        else *out = rn_bool(equal != rn_name_is(name, "!="));
        return true;
    }
    if (rn_name_is(name, "class")) *out = rn_obj(RN_CLASS, rn_class_of(L, recv));
    else if (rn_name_is(name, "nil?")) *out = rn_bool(recv.type == RN_NIL);
    else if (rn_name_is(name, "itself")) *out = recv;
    else if (rn_name_is(name, "!")) *out = rn_bool(!rn_truthy(recv));
    else return false;
    return !argc || rn_fail(L, RN_ARGUMENT, "expected no arguments");
}

static bool dispatch_builtin(RN_METHOD_ARGS)
{
#define TRY(handler) do { \
    if (handler(L, recv, name, argc, argv, block, out)) return true; \
    if (L->status != RN_OK) return false; \
} while (0)
    switch (recv.type) {
    case RN_INTEGER: case RN_FLOAT: case RN_BIGINT: TRY(rn_numeric_method); break;
    case RN_STRING: case RN_SYMBOL: TRY(rn_string_method); break;
    case RN_ARRAY:
        if (argc == 1 && argv[0].type == RN_INTEGER && rn_name_is(name, "[]")) {
            *out = rn_array_get(recv.as.array, argv[0].as.i);
            return true;
        }
        if (argc == 2 && argv[0].type == RN_INTEGER && rn_name_is(name, "[]=")) {
            *out = argv[1];
            return rn_array_set(L, recv.as.array, argv[0].as.i, *out);
        }
        TRY(rn_collection_method);
        break;
    case RN_HASH: TRY(rn_collection_method); break;
    case RN_CLASS:
        TRY(obj_construct);
        TRY(obj_accessor_method);
        TRY(obj_class_method);
        TRY(obj_module_method);
        if (recv.as.klass == L->classes[RN_INTEGER]) TRY(rn_numeric_method);
        break;
    case RN_OBJECT:
        if (recv.as.instance == L->main.as.instance) {
            TRY(obj_module_method);
            if (rn_name_is(name, "alias_method") || rn_name_is(name, "undef_method"))
                return obj_class_method(L, rn_obj(RN_CLASS, L->object_class), name,
                                        argc, argv, block, out);
        }
        TRY(obj_exception_method);
        break;
    default: break;
    }
    TRY(obj_ivar_method);
    if (rn_name_is(name, "respond_to?")) TRY(obj_response);
    TRY(rn_core_method);
    TRY(basic);
    TRY(obj_reflection);
#undef TRY
    return missing(L, recv, name, argc, argv, block, out);
}

bool rn_send(RN_METHOD_ARGS)
{
    if (L->status != RN_OK) return false;
    if (!name || argc < 0 || (argc && !argv)) return rn_fail(L, RN_API, "invalid send");
    Class *owner;
    Value method;
    if (obj_lookup(L, recv, name, &owner, &method)) {
        if (!rn_truthy(method)) return missing(L, recv, name, argc, argv, block, out);
        return obj_invoke(L, recv, owner, method, argc, argv, block, out);
    }
    if (L->status != RN_OK) return false;
    if (recv.type == RN_USERDATA && L->user_methods) {
        rn_CFunction fn = rn_usermethod(L, recv, name);
        if (fn) return rn_invoke_usermethod(L, recv, fn, argc, argv, out);
        if (L->status != RN_OK) return false;
    }
    if (L->natives->len) {
        if (name->len >= 64 && !rn_charge(L, name->len / 64)) return false;
        method = rn_table_get(L->natives, name);
        if (method.type == RN_NATIVE)
            return rn_invoke_native(L, method.as.native, argc, argv, out);
    }
    /* A builtin may send again without crossing a bytecode frame. Bound
     * this path too, including nested sends through Enumerable#reduce. */
    if (!rn_enter(L)) return false;
    bool ok = dispatch_builtin(L, recv, name, argc, argv, block, out);
    rn_leave(L);
    return ok;
}
