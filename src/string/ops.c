#include "str.h"

static bool concat_bytes(rn_State *L, const String *s, const char *bytes, size_t count,
                         Value *out) {
    if (s->len > SIZE_MAX - count)
        return rn_fail(L, RN_RANGE, "string too long");
    size_t len = s->len + count;
    if (!rn_charge(L, len)) return false;
    String *result = rn_string_new(L, len);
    if (!result) return false;
    memcpy(result->data, s->data, s->len);
    memcpy(result->data + s->len, bytes, count);
    result->hash = rn_string_hash_extend(s->hash, bytes, count);
    *out = rn_obj(RN_STRING, result);
    return true;
}

bool rn_str_append_ascii(rn_State *L, String *s, const char *bytes, size_t count, Value *out) {
    if (!concat_bytes(L, s, bytes, count, out)) return false;
    if (rn_str_ascii(s)) out->as.str->chars = UINT16_MAX;
    return true;
}

bool rn_str_concat(rn_State *L, const String *s, Value rhs, Value *out) {
    if (rhs.type != RN_STRING)
        return rn_fail(L, RN_TYPE, "expected String for concatenation");
    const String *t = rhs.as.str;
    if (!concat_bytes(L, s, t->data, t->len, out)) return false;
    if (s->chars == UINT16_MAX && t->chars == UINT16_MAX) out->as.str->chars = UINT16_MAX;
    return true;
}

static bool ops_repeat(rn_State *L, const String *s, Value rhs, Value *out) {
    int64_t count;
    if (rhs.type == RN_INTEGER) count = rhs.as.i;
    else if (rhs.type == RN_FLOAT && rhs.as.f >= -0x1p63 && rhs.as.f < 0x1p63)
        count = (int64_t)rhs.as.f;
    else if (rhs.type == RN_BIGINT || rhs.type == RN_FLOAT)
        return rn_fail(L, RN_RANGE, "repetition count out of range");
    else return rn_fail(L, RN_TYPE, "expected integer repetition count");
    if (count < 0) return rn_fail(L, RN_ARGUMENT, "negative argument");
    if (s->len && (uint64_t)count > SIZE_MAX / s->len)
        return rn_fail(L, RN_RANGE, "string too long");
    size_t len = s->len * (size_t)count;
    if (!rn_charge(L, len)) return false;
    String *result = rn_string_new(L, len);
    if (!result) return false;
    if (len) {
        memcpy(result->data, s->data, s->len);
        /* Double the filled prefix. The final copy may use just part of it. */
        for (size_t used = s->len; used < len;) {
            size_t n = used < len - used ? used : len - used;
            memcpy(result->data + used, result->data, n);
            used += n;
        }
    }
    rn_string_seal(result);
    *out = rn_obj(RN_STRING, result);
    return true;
}

bool rn_str_ops(RN_METHOD_ARGS) {
    (void)block;
    if (!rn_isstr(recv)) return false;
    Op op;
    if (recv.type == RN_STRING && rn_name_is(name, "+")) op = OP_ADD;
    else if (recv.type == RN_STRING && rn_name_is(name, "*")) op = OP_MUL;
    else if (rn_name_is(name, "==") || rn_name_is(name, "===") || rn_name_is(name, "eql?")) op = OP_EQ;
    else if (rn_name_is(name, "!=")) op = OP_NE;
    else if (rn_name_is(name, "<=>")) op = OP_CMP;
    else if (rn_name_is(name, "<")) op = OP_LT;
    else if (rn_name_is(name, ">")) op = OP_GT;
    else if (rn_name_is(name, "<=")) op = OP_LE;
    else if (rn_name_is(name, ">=")) op = OP_GE;
    else return false;
    if (argc != 1)
        return rn_fail(L, RN_ARGUMENT, "wrong number of arguments (given %d, expected 1)", argc);
    const String *s = recv.as.str;
    Value rhs = argv[0];
    if (op == OP_ADD) return rn_str_concat(L, s, rhs, out);
    if (op == OP_MUL) return ops_repeat(L, s, rhs, out);
    if (recv.type != rhs.type) {
        if (op == OP_CMP) *out = rn_nil();
        else if (op == OP_EQ || op == OP_NE) *out = rn_bool(op == OP_NE);
        else return rn_fail(L, RN_ARGUMENT, "cannot compare values of different types");
        return true;
    }
    const String *t = rhs.as.str;
    if ((op == OP_EQ || op == OP_NE) && (s->len != t->len || s->hash != t->hash)) {
        *out = rn_bool(op == OP_NE);
        return true;
    }
    size_t common = s->len < t->len ? s->len : t->len;
    if (s != t && !rn_charge(L, common)) return false;
    int cmp = s == t ? 0 : memcmp(s->data, t->data, common);
    if (!cmp) cmp = (s->len > t->len) - (s->len < t->len);
    switch (op) {
    case OP_EQ: *out = rn_bool(cmp == 0); break;
    case OP_NE: *out = rn_bool(cmp != 0); break;
    case OP_LT: *out = rn_bool(cmp < 0); break;
    case OP_GT: *out = rn_bool(cmp > 0); break;
    case OP_LE: *out = rn_bool(cmp <= 0); break;
    case OP_GE: *out = rn_bool(cmp >= 0); break;
    default: *out = rn_int((cmp > 0) - (cmp < 0)); break;
    }
    return true;
}
