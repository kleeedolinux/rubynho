#include "object.h"

static bool array_new(rn_State *L, int argc, const Value *argv, Value block, Value *out)
{
    if (argc > 2) return rn_fail(L, RN_ARGUMENT, "expected 0..2 arguments");
    size_t count = 0;
    Array *copy = NULL;
    if (argc == 1 && argv[0].type == RN_ARRAY) {
        copy = argv[0].as.array;
        count = copy->len;
    } else if (argc) {
        Value n = argv[0];
        if (n.type == RN_BIGINT) return rn_fail(L, RN_RANGE, "array too large");
        if (n.type == RN_FLOAT) {
            if (!(n.as.f >= -0x1p63 && n.as.f < 0x1p63))
                return rn_fail(L, RN_RANGE, "invalid array size");
            n = rn_int((int64_t)n.as.f);
        }
        if (n.type != RN_INTEGER) return rn_fail(L, RN_TYPE, "expected integer array size");
        if (n.as.i < 0) return rn_fail(L, RN_ARGUMENT, "negative array size");
        if ((uint64_t)n.as.i > SIZE_MAX / sizeof(Value))
            return rn_fail(L, RN_RANGE, "array too large");
        count = (size_t)n.as.i;
    }

    if (!rn_charge(L, count)) return false;
    Array *a = rn_array(L, count);
    if (!a) return false;
    Value result = rn_obj(RN_ARRAY, a);
    if (copy) {
        if (count) memcpy(a->items, copy->items, count * sizeof(Value));
        a->len = count;
    } else if (block.type == RN_NIL) {
        Value fill = argc == 2 ? argv[1] : rn_nil();
        while (a->len < count) a->items[a->len++] = fill;
    } else {
        /* Keep both the array and its populated prefix visible across yields. */
        const size_t top = L->top;
        if (!rn_push(L, result)) return false;
        while (a->len < count) {
            Value index = rn_int((int64_t)a->len), item;
            if (!rn_call_proc(L, block, 1, &index, &item)) {
                L->top = top;
                return false;
            }
            a->items[a->len++] = item;
        }
        L->top = top;
    }
    *out = result;
    return true;
}

static bool initialize(rn_State *L, Value instance, int argc, const Value *argv, Value block)
{
    /* A fresh instance has no singleton methods. The first lookup in
     * its own class has no ancestor charge. Probe by bytes to avoid a
     * temporary Ruby string for every user-defined constructor call. */
    Value method, ignored;
    Class *owner = instance.as.instance->klass;
    if (rn_hash_find_bytes(owner->methods, "initialize", 10, RN_SYMBOL, &method) &&
        method.type != RN_NIL)
        return obj_invoke(L, instance, owner, method, argc, argv, block, &ignored);
    String *name = rn_string(L, "initialize", 10);
    if (!name) return false;
    if (obj_lookup(L, instance, name, &owner, &method))
        return obj_invoke(L, instance, owner, method, argc, argv, block, &ignored);
    if (L->status != RN_OK) return false;
    if (obj_exception_method(L, instance, name, argc, argv, block, &ignored)) return true;
    if (L->status != RN_OK) return false;
    return argc == 0 || rn_fail(L, RN_ARGUMENT, "expected no arguments");
}

bool obj_construct(RN_METHOD_ARGS)
{
    if (recv.type != RN_CLASS || !rn_name_is(name, "new")) return false;
    Class *klass = recv.as.klass;
    if (klass->module) return false;
    if (klass == L->classes[RN_ARRAY]) return array_new(L, argc, argv, block, out);
    if (klass == L->classes[RN_HASH]) {
        if (argc > 1 || (argc && block.type != RN_NIL))
            return rn_fail(L, RN_ARGUMENT, "expected a default value or a block");
        Hash *h = rn_hash(L);
        if (!h) return false;
        if (argc || block.type != RN_NIL) {
            h->defaults = rn_array(L, 2);
            if (!h->defaults || !rn_array_push(L, h->defaults, argc ? argv[0] : rn_nil()) ||
                !rn_array_push(L, h->defaults, block)) return false;
        }
        *out = rn_obj(RN_HASH, h);
        return true;
    }
    if (klass == L->classes[RN_STRING]) {
        if (argc > 1) return rn_fail(L, RN_ARGUMENT, "expected 0..1 arguments");
        if (argc && argv[0].type != RN_STRING)
            return rn_fail(L, RN_TYPE, "expected a String");
        String *s = argc ? argv[0].as.str : NULL;
        if (s && !rn_charge(L, s->len)) return false;
        *out = rn_str(L, s ? s->data : "", s ? s->len : 0);
        return out->type == RN_STRING;
    }
    if (klass == L->classes[RN_RANGE_VALUE]) {
        if (argc != 2 && argc != 3) return rn_fail(L, RN_ARGUMENT, "expected 2..3 arguments");
        Range *range = rn_alloc_obj(L, RN_RANGE_VALUE, sizeof(*range));
        if (!range) return false;
        range->start = argv[0];
        range->end = argv[1];
        range->exclusive = argc == 3 && rn_truthy(argv[2]);
        *out = rn_obj(RN_RANGE_VALUE, range);
        return true;
    }
    if (klass == L->classes[RN_PROC]) {
        if (argc || block.type != RN_PROC)
            return rn_fail(L, RN_ARGUMENT, "Proc.new requires a block and no arguments");
        *out = block;
        return true;
    }
    if (klass == L->classes[RN_USERDATA] || klass == L->classes[RN_CLASS] || klass == L->module_class || klass == L->enumerator_class ||
        klass == L->classes[RN_NIL] || klass == L->classes[RN_BOOL] ||
        klass == L->false_class || klass == L->classes[RN_INTEGER] ||
        klass == L->classes[RN_FLOAT] || klass == L->classes[RN_SYMBOL])
        return rn_fail(L, RN_TYPE, "cannot instantiate %.120s", klass->name->data);

    Instance *instance = rn_alloc_obj(L, RN_OBJECT, sizeof(*instance));
    if (!instance) return false;
    instance->klass = klass;
    Value result = rn_obj(RN_OBJECT, instance);
    const size_t top = L->top;
    if (!rn_push(L, result)) return false;
    bool ok = initialize(L, result, argc, argv, block);
    L->top = top;
    if (ok) *out = result; /* Ruby ignores initialize's return value. */
    return ok;
}
