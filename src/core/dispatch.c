#include "core.h"
#include "string/str.h"

static bool format(rn_State *L, int argc, const Value *argv, bool print, Value *out)
{
    if (!argc) return rn_fail(L, RN_ARGUMENT, "missing format string");
    if (argv[0].type != RN_STRING) return rn_fail(L, RN_TYPE, "expected a format string");
    if (!rn_charge(L, (uint64_t)argc)) return false;
    String *percent = rn_string(L, "%", 1);
    if (!percent) return false;
    Array *args = rn_array(L, (size_t)argc - 1);
    if (!args) return false;
    for (int i = 1; i < argc; ++i)
        if (!rn_array_push(L, args, argv[i])) return false;
    Value values = rn_obj(RN_ARRAY, args);
    if (!rn_str_percent(L, argv[0], percent, 1, &values, rn_nil(), out)) return false;
    if (!print) return true;
    if (!rn_push(L, *out)) return false;
    bool ok = rn_write(L, out->as.str->data, out->as.str->len);
    --L->top;
    *out = rn_nil();
    return ok;
}

bool rn_core_method(RN_METHOD_ARGS)
{
    /* An unrecognized method falls through. Any pending error, including
     * the VM's nonlocal block exit, terminates lookup immediately. */
#define TRY(method) do { \
    if (method(L, recv, name, argc, argv, block, out)) return true; \
    if (L->status != RN_OK) return false; \
} while (0)
    if (recv.type == RN_RANGE_VALUE) TRY(rn_core_range);
    if (recv.type == RN_ARRAY || recv.type == RN_HASH || recv.type == RN_RANGE_VALUE ||
        (recv.type == RN_OBJECT && recv.as.instance->klass == L->enumerator_class))
        TRY(rn_core_enumerable);
    if (recv.type == RN_CLASS) TRY(rn_core_math);
    if (rn_isnum(recv) || rn_name_is(name, "loop")) TRY(rn_core_iterations);
    if (recv.type == RN_NIL || (name->len && name->data[0] >= 'A' && name->data[0] <= 'Z')) {
        TRY(rn_core_objectconv);
        TRY(rn_core_numconv);
    }
    TRY(rn_core_output);
    TRY(rn_core_proc);
    TRY(rn_core_exception);
#undef TRY
    bool print = rn_name_is(name, "printf");
    if (print || rn_name_is(name, "sprintf") || rn_name_is(name, "format"))
        return format(L, argc, argv, print, out);
    return false;
}
