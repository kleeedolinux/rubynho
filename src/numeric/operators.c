#include "num.h"
#include "small.h"
#include "string/str.h"

static const char *const names[] = {
    [OP_ADD] = "+", [OP_SUB] = "-", [OP_MUL] = "*", [OP_DIV] = "/",
    [OP_MOD] = "%", [OP_POW] = "**", [OP_NEG] = "-@", [OP_NOT] = "!",
    [OP_BNOT] = "~", [OP_EQ] = "==", [OP_NE] = "!=", [OP_LT] = "<",
    [OP_GT] = ">", [OP_LE] = "<=", [OP_GE] = ">=", [OP_CMP] = "<=>",
    [OP_CASE_EQ] = "===", [OP_AND] = "&", [OP_OR] = "|", [OP_XOR] = "^",
    [OP_SHL] = "<<", [OP_SHR] = ">>"
};

static bool send_op(rn_State *L, Op op, Value a, const Value *arg, Value *out)
{
    size_t top = L->top;
    /* A cached unmetered miss for String#+ can skip allocating the operator
     * name. Class edits and GC invalidate dispatch. Never pass this weak
     * name to a callback, and keep the original stack and depth guards. */
    bool concat = op == OP_ADD && a.type == RN_STRING && arg && arg->type == RN_STRING;
    if (concat && L->status == RN_OK && top < RN_STACK_MAX &&
        L->depth < L->config.call_limit && !L->keyword_slot) {
        size_t n = sizeof L->dispatch / sizeof *L->dispatch;
        const DispatchEntry *entry = &L->dispatch[rn_string_hash("+", 1) % n];
        if (entry->klass == L->classes[RN_STRING] && !entry->owner &&
            rn_name_is(entry->name, "+") &&
            (!L->natives->len || rn_table_get(L->natives, entry->name).type != RN_NATIVE))
            return rn_str_concat(L, a.as.str, *arg, out);
    }
    String *name = rn_string(L, names[op], strlen(names[op]));
    if (!name || !rn_push(L, rn_obj(RN_STRING, name))) return false;
    if (concat) name->frozen = true;
    bool ok = rn_send(L, a, name, arg != NULL, arg, rn_nil(), out);
    L->top = top;
    return ok;
}

bool rn_unary(rn_State *L, Op op, Value a, Value *out)
{
    if (op == OP_NOT) {
        *out = rn_bool(!rn_truthy(a));
        return true;
    }
    if (op != OP_NEG && op != OP_BNOT)
        return rn_fail(L, RN_RUNTIME, "invalid unary operator");
    if (!rn_isnum(a)) return send_op(L, op, a, NULL, out);
    if (op == OP_BNOT) return num_bits(L, OP_XOR, a, rn_int(-1), out);
    if (a.type == RN_FLOAT) *out = rn_float(-a.as.f);
    else if (a.type == RN_INTEGER && a.as.i != INT64_MIN) *out = rn_int(-a.as.i);
    else return num_big_ops(L, OP_SUB, rn_int(0), a, out);
    return true;
}

static bool operators_compare(rn_State *L, Op op, Value a, Value b, Value *out)
{
    if (a.type == RN_BIGINT && b.type == RN_BIGINT &&
        a.as.big->len == b.as.big->len && !rn_charge(L, a.as.big->len)) return false;
    int n = num_cmp(a, b);
    switch (op) {
    case OP_EQ: case OP_CASE_EQ: *out = rn_bool(n == 0); break;
    case OP_NE: *out = rn_bool(n != 0); break;
    case OP_LT: *out = rn_bool(n == -1); break;
    case OP_LE: *out = rn_bool(n <= 0); break;
    case OP_GT: *out = rn_bool(n == 1); break;
    case OP_GE: *out = rn_bool(n == 0 || n == 1); break;
    default: *out = n == 2 ? rn_nil() : rn_int(n); break;
    }
    return true;
}

static bool int_div_slow(rn_State *L, Op op, Value a, Value b, Value *out)
{
    if (a.type == RN_BIGINT || b.type == RN_BIGINT) return num_big_div(L, op, a, b, out);
    if (!b.as.i) return rn_fail(L, RN_ZERO_DIVISION, "divided by 0");
    /* num_small handled every other case except INT64_MIN / -1. */
    return rn_unary(L, OP_NEG, a, out);
}

static bool int_power(rn_State *L, Value a, Value b, Value *out)
{
    bool negative = b.type == RN_BIGINT ? b.as.big->neg : b.as.i < 0;
    bool odd = b.type == RN_BIGINT ? (b.as.big->limbs[0] & 1u) != 0 : b.as.i % 2 != 0;
    if (b.type == RN_INTEGER && b.as.i == 0) *out = rn_int(1);
    else if (a.type == RN_INTEGER && a.as.i == 0) {
        if (negative) return rn_fail(L, RN_ZERO_DIVISION, "divided by 0");
        *out = rn_int(0);
    } else if (a.type == RN_INTEGER && (a.as.i == 1 || a.as.i == -1))
        *out = rn_int(odd ? a.as.i : 1);
    else if (negative) return rn_fail(L, RN_RANGE, "rational exponentiation is unsupported");
    else if (b.type == RN_BIGINT || b.as.i >= NUM_MAX_LIMBS * 32)
        return rn_fail(L, RN_LIMIT, "integer too large");
    else if (a.type == RN_INTEGER && (a.as.i == 2 || a.as.i == -2))
        return num_bits(L, OP_SHL, rn_int(a.as.i < 0 && odd ? -1 : 1), b, out);
    else {
        Value product = rn_int(1);
        uint64_t n = (uint64_t)b.as.i;
        while (n) {
            if ((n & 1) && !rn_binary(L, OP_MUL, product, a, &product)) return false;
            n >>= 1;
            if (n && !rn_binary(L, OP_MUL, a, a, &a)) return false;
        }
        *out = product;
    }
    return true;
}

static bool other_op(rn_State *L, Op op, Value a, Value b, Value *out)
{
    if (a.type == RN_BOOL || a.type == RN_NIL) {
        bool x = rn_truthy(a), y = rn_truthy(b);
        if (op == OP_AND) { *out = rn_bool(x && y); return true; }
        if (op == OP_OR) { *out = rn_bool(x || y); return true; }
        if (op == OP_XOR) { *out = rn_bool(x != y); return true; }
    }
    if ((op == OP_EQ || op == OP_NE || (op == OP_CASE_EQ &&
            a.type != RN_CLASS && a.type != RN_RANGE_VALUE && a.type != RN_PROC))
            && a.type != RN_OBJECT) {
        bool equal;
        if (!col_equal_budget(L, a, b, &equal)) return false;
        *out = rn_bool(equal != (op == OP_NE));
        return true;
    }
    if (rn_isnum(a)) {
        if (op == OP_CMP) { *out = rn_nil(); return true; }
        return rn_fail(L, RN_TYPE, "expected numeric operand");
    }
    return send_op(L, op, a, &b, out);
}

bool rn_binary(rn_State *L, Op op, Value a, Value b, Value *out)
{
    if (op < OP_ADD || op > OP_SHR || (op >= OP_NEG && op <= OP_BNOT))
        return rn_fail(L, RN_RUNTIME, "invalid binary operator");
    if (a.type == RN_INTEGER && b.type == RN_INTEGER &&
        num_small(op, a.as.i, b.as.i, out)) return true;
    if (!rn_isnum(a) || !rn_isnum(b)) return other_op(L, op, a, b, out);
    if (op >= OP_AND) return num_bits(L, op, a, b, out);
    if (op >= OP_EQ) return operators_compare(L, op, a, b, out);
    if (a.type == RN_FLOAT || b.type == RN_FLOAT) return num_float_ops(L, op, a, b, out);
    if (op == OP_DIV || op == OP_MOD) return int_div_slow(L, op, a, b, out);
    if (op == OP_POW) return int_power(L, a, b, out);
    return num_big_ops(L, op, a, b, out);
}

bool rn_numeric_method(RN_METHOD_ARGS)
{
    if (recv.type == RN_CLASS && recv.as.klass == L->classes[RN_INTEGER] &&
        rn_name_is(name, "sqrt")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "Integer.sqrt expects one argument");
        return num_sqrt(L, argv[0], out);
    }
    if (!rn_isnum(recv)) return false;
    if (name->len > 0 && name->len <= 3 &&
        (name->data[0] < 'a' || name->data[0] > 'z')) {
        for (int op = OP_ADD; op <= OP_SHR; ++op) {
            if (!rn_name_is(name, names[op])) continue;
            bool unary = op >= OP_NEG && op <= OP_BNOT;
            if (argc != !unary) return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
            if (unary) return rn_unary(L, (Op)op, recv, out);
            return rn_binary(L, (Op)op, recv, argv[0], out);
        }
    }
    if (num_basic_method(L, recv, name, argc, argv, block, out)) return true;
    if (L->status != RN_OK) return false;
    if (num_extra_method(L, recv, name, argc, argv, block, out)) return true;
    if (L->status != RN_OK) return false;
    return num_round_method(L, recv, name, argc, argv, block, out);
}
