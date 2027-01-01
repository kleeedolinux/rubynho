#include "object.h"
#include <float.h>
#include <math.h>

/* Publish each class in this state's constant table. Its method and variable
 * tables stay empty until the first definition. */
static Class *builtin(rn_State *L, const char *name, Class *super)
{
    Class *klass = rn_alloc_obj(L, RN_CLASS, sizeof(*klass));
    if (!klass) return NULL;
    klass->name = rn_string(L, name, strlen(name));
    klass->super = super;
    if (!klass->name) return NULL;
    klass->name->frozen = true;
    if (!rn_table_set(L, L->constants, klass->name, rn_obj(RN_CLASS, klass))) return NULL;
    return klass;
}

static bool number(rn_State *L, Class *owner, const char *name, double value)
{
    String *key = rn_string(L, name, strlen(name));
    return key && rn_set_const(L, owner, key, rn_float(value));
}

static bool init_modules(rn_State *L)
{
    Class *kernel = builtin(L, "Kernel", NULL);
    if (!kernel) return false;
    Class *enumerable = builtin(L, "Enumerable", NULL);
    if (!enumerable) return false;
    Class *math = builtin(L, "Math", NULL);
    if (!math) return false;
    kernel->module = enumerable->module = math->module = true;

    String *include = rn_string(L, "include", 7);
    if (!include) return false;
    Class *targets[] = {L->object_class, L->classes[RN_ARRAY], L->classes[RN_HASH],
                        L->classes[RN_RANGE_VALUE], L->enumerator_class};
    for (size_t i = 0; i < sizeof(targets) / sizeof(*targets); ++i) {
        Value arg = rn_obj(RN_CLASS, i == 0 ? kernel : enumerable), ignored;
        if (!obj_module_method(L, rn_obj(RN_CLASS, targets[i]), include, 1,
                               &arg, rn_nil(), &ignored)) return false;
    }

    Class *real = L->classes[RN_FLOAT];
    return number(L, math, "PI", 3.14159265358979323846) &&
           number(L, math, "E", 2.71828182845904523536) &&
           number(L, real, "EPSILON", DBL_EPSILON) &&
           number(L, real, "MIN", DBL_MIN) &&
           number(L, real, "MAX", DBL_MAX) &&
           number(L, real, "NAN", NAN) &&
           number(L, real, "INFINITY", INFINITY);
}

static bool engine_info(rn_State *L)
{
    /* RUBY_VERSION is the target language version. The runtime has its
     * own independent version and does not claim to be CRuby. */
    static const char *const info[][2] = {
        {"RUBY_ENGINE", "rubynho"},
        {"RUBY_ENGINE_VERSION", RN_VERSION},
        {"RUBY_VERSION", "4.0.0"}
    };
    for (size_t i = 0; i < sizeof info / sizeof *info; ++i) {
        Value key = rn_symbol(L, info[i][0], strlen(info[i][0]));
        Value value = rn_str(L, info[i][1], strlen(info[i][1]));
        if (key.type != RN_SYMBOL || value.type != RN_STRING) return false;
        value.as.str->frozen = true;
        if (!rn_hash_set(L, L->constants, key, value)) return false;
    }
    Value key = rn_symbol(L, "ARGV", 4);
    Array *args = rn_array(L, 0);
    return key.type == RN_SYMBOL && args &&
           rn_hash_set(L, L->constants, key, rn_obj(RN_ARRAY, args));
}

bool rn_init_classes(rn_State *L)
{
    Class *basic = builtin(L, "BasicObject", NULL);
    if (!basic) return false;
    Class *object = builtin(L, "Object", basic);
    if (!object) return false;
    L->object_class = object;
    L->classes[RN_OBJECT] = object;
    Class *module = builtin(L, "Module", object);
    if (!module) return false;
    L->module_class = module;
    Class *numeric = builtin(L, "Numeric", object);
    if (!numeric) return false;

    static const char *const names[] = {
        [RN_NIL] = "NilClass", [RN_BOOL] = "TrueClass",
        [RN_INTEGER] = "Integer", [RN_FLOAT] = "Float",
        [RN_STRING] = "String", [RN_SYMBOL] = "Symbol",
        [RN_ARRAY] = "Array", [RN_HASH] = "Hash",
        [RN_RANGE_VALUE] = "Range", [RN_CLASS] = "Class",
        [RN_PROC] = "Proc", [RN_USERDATA] = "Userdata"
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        if (!names[i]) continue;
        Class *super = object;
        if (i == RN_CLASS) super = module;
        if (i == RN_INTEGER || i == RN_FLOAT) super = numeric;
        L->classes[i] = builtin(L, names[i], super);
        if (!L->classes[i]) return false;
    }
    L->false_class = builtin(L, "FalseClass", object);
    if (!L->false_class) return false;
    L->classes[RN_BIGINT] = L->classes[RN_INTEGER];
    L->classes[RN_NATIVE] = L->classes[RN_FUNCTION] = L->classes[RN_PROC];
    L->classes[RN_ENV] = object;
    L->enumerator_class = builtin(L, "Enumerator", object);
    if (!L->enumerator_class) return false;
    if (!init_modules(L) || !engine_info(L)) return false;

    Class *exception = builtin(L, "Exception", object);
    if (!exception) return false;
    L->exception_class = exception;
    Class *standard = builtin(L, "StandardError", exception);
    if (!standard) return false;
    Class *name_error = builtin(L, "NameError", standard);
    if (!name_error || !builtin(L, "NoMethodError", name_error)) return false;
    Class *index_error = builtin(L, "IndexError", standard);
    if (!index_error || !builtin(L, "KeyError", index_error)) return false;
    if (!builtin(L, "StopIteration", index_error)) return false;
    Class *runtime_error = builtin(L, "RuntimeError", standard);
    if (!runtime_error || !builtin(L, "FrozenError", runtime_error)) return false;
    static const char *const errors[] = {
        "TypeError", "ArgumentError", "RangeError",
        "ZeroDivisionError", "LocalJumpError"
    };
    for (size_t i = 0; i < sizeof(errors) / sizeof(*errors); ++i) {
        if (!builtin(L, errors[i], standard)) return false;
    }

    Class *pattern_error = builtin(L, "NoMatchingPatternError", standard);
    if (!pattern_error) return false;
    L->pattern_key_error = builtin(L, "NoMatchingPatternKeyError", pattern_error);
    if (!L->pattern_key_error) return false;

    Instance *main = rn_alloc_obj(L, RN_OBJECT, sizeof(*main));
    if (!main) return false;
    main->klass = object;
    L->main = rn_obj(RN_OBJECT, main);
    return true;
}

Class *rn_class_of(rn_State *L, Value v)
{
    if (v.type == RN_OBJECT) return v.as.instance->klass;
    if (v.type == RN_BOOL && !v.as.boolean) return L->false_class;
    if (v.type == RN_CLASS && v.as.klass->module) return L->module_class;
    if ((unsigned)v.type > RN_USERDATA) return L->object_class;
    return L->classes[v.type];
}
