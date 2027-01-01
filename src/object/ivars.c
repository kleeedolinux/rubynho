#include "object.h"
#include "shapes.h"
#include "collections/local.h"
#include "../lex/lex.h"

static Fields **ivar_slot(Value recv)
{
    if (recv.type == RN_OBJECT) return &recv.as.instance->ivars;
    if (recv.type == RN_CLASS) return &recv.as.klass->ivars;
    return NULL;
}

static bool ivars_lookup(Fields **slot, String *name, Value *out)
{
    Fields *fields = slot ? *slot : NULL;
    if (!fields) return false;
    if (fields->large)
        return rn_hash_find(fields->large, rn_obj(RN_SYMBOL, name), out);
    Value *item = rn_untracked_slot(fields, name);
    if (item && out) *out = *item;
    return item != NULL;
}

bool rn_ivar_defined(Value recv, String *name)
{
    return ivars_lookup(ivar_slot(recv), name, NULL);
}

bool rn_get_ivar(rn_State *L, Value recv, String *name, Value *out)
{
    if (name->len >= 64 && !rn_charge(L, name->len / 64)) return false;
    Value *existing = rn_shape_slot(L, recv, name);
    if (existing) *out = *existing;
    else if (!ivars_lookup(ivar_slot(recv), name, out)) *out = rn_nil();
    return true;
}

/* Populate a new hash before publishing it. Allocation and quota failures
 * leave the compact vector intact. No Ruby calls or GC steps occur here. */
static bool promote_fields(rn_State *L, Value recv, Fields **slot, String *name, Value value)
{
    Fields *old = *slot;
    Hash *h = col_expand_fields(L, old);
    if (!h) return false;
    if (!rn_hash_set(L, h, rn_obj(RN_SYMBOL, name), value)) return false;

    /* A new hash is born marked during marking. Preserve the old outgoing
     * edges before moving them out of an owner still awaiting its scan. */
    if (old) rn_gc_before_bulk(L, recv.as.obj);
    Fields *wide = rn_resize(L, old, rn_fields_size(old), sizeof *wide);
    if (!wide) return false;
    wide->len = (uint32_t)h->len;
    wide->cap = 0;
    wide->large = h;
    *slot = wide;
    return true;
}

static bool append_field(rn_State *L, Value recv, Fields **slot, String *name, Value value)
{
    Fields *fields = *slot;
    size_t n = fields ? fields->len : 0;
    if (n == RN_SMALL_FIELDS || name->len >= 64)
        return promote_fields(L, recv, slot, name, value);
    /* A mutable reflection argument must not rename the field later. */
    if (!name->frozen) {
        if (!rn_charge(L, 1)) return false;
        name = rn_string(L, name->data, name->len);
        if (!name) return false;
        name->frozen = true;
    }
    if (!fields || n == fields->cap) {
        size_t cap = n ? n * 2 : 1;
        size_t bytes = sizeof *fields + cap * sizeof(Field);
        fields = rn_resize(L, fields, rn_fields_size(fields), bytes);
        if (!fields) return false;
        fields->large = NULL;
        fields->cap = (uint32_t)cap;
        *slot = fields;
    }
    fields->entries[n] = (Field){name, value};
    fields->len = (uint32_t)n + 1;
    return true;
}

bool rn_set_ivar(rn_State *L, Value recv, String *name, Value value)
{
    if (name->len >= 64 && !rn_charge(L, name->len / 64)) return false;
    Fields **slot = ivar_slot(recv);
    if (!slot) return rn_fail(L, RN_TYPE, "cannot set instance variables on this receiver");
    Fields *fields = *slot;
    Value *existing = rn_shape_slot(L, recv, name);
    if (!existing && fields && !fields->large)
        existing = rn_untracked_slot(fields, name);
    if (existing) {
        rn_gc_preserve(L, *existing);
        *existing = value;
        return true;
    }
    if (fields && fields->large) {
        Hash *h = fields->large;
        if (!rn_hash_set(L, h, rn_obj(RN_SYMBOL, name), value)) return false;
        if (h->len == fields->len) return true;
        fields->len = (uint32_t)h->len;
    } else if (!append_field(L, recv, slot, name, value)) return false;
    if (recv.type == RN_OBJECT) rn_shape_append(L, recv.as.instance);
    return true;
}

/* Reflection must accept exactly the same identifiers as source code. */
static bool check_name(rn_State *L, Value arg)
{
    if (!rn_isstr(arg))
        return rn_fail(L, RN_TYPE, "expected a symbol or string");
    const String *s = arg.as.str;
    if (!rn_charge(L, s->len)) return false;
    if (s->len > 1 && s->data[0] == '@' &&
        lex_identifier_length(s->data + 1, s->len - 1) == s->len - 1) return true;
    return rn_fail(L, RN_NAME, "invalid instance variable name");
}

bool obj_ivar_method(RN_METHOD_ARGS)
{
    (void)block;
    if (rn_name_is(name, "instance_variables")) {
        if (argc != 0) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
        Fields **slot = ivar_slot(recv);
        Fields *h = slot ? *slot : NULL;
        size_t count = h ? h->len : 0;
        if (count && !rn_charge(L, count)) return false;
        Array *names = rn_array(L, count);
        if (!names) return false;
        for (size_t i = 0; i < count; ++i) {
            if (!rn_array_push(L, names, rn_obj(RN_SYMBOL, rn_field_name(h, i)))) return false;
        }
        *out = rn_obj(RN_ARRAY, names);
        return true;
    }

    bool set = rn_name_is(name, "instance_variable_set");
    bool defined = rn_name_is(name, "instance_variable_defined?");
    if (!set && !defined && !rn_name_is(name, "instance_variable_get")) return false;
    if (argc != (set ? 2 : 1))
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
    if (!check_name(L, argv[0])) return false;
    String *ivar = argv[0].as.str;
    if (set) {
        if (!rn_set_ivar(L, recv, ivar, argv[1])) return false;
        *out = argv[1];
    } else if (defined) {
        Value ignored;
        *out = rn_bool(rn_shape_slot(L, recv, ivar) ||
                       ivars_lookup(ivar_slot(recv), ivar, &ignored));
    } else {
        return rn_get_ivar(L, recv, ivar, out);
    }
    return true;
}
