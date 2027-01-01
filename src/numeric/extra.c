#include "num.h"

static bool extra_pair(rn_State *L, Value x, Value y, Value *out)
{
    Array *a = rn_array(L, 2);
    if (!a || !rn_array_push(L, a, x) || !rn_array_push(L, a, y)) return false;
    *out = rn_obj(RN_ARRAY, a);
    return true;
}

static bool division(rn_State *L, String *name, Value x, Value y, Value *out)
{
    if (!rn_isnum(y)) return rn_fail(L, RN_TYPE, "expected numeric divisor");
    if (rn_name_is(name, "fdiv"))
        return rn_binary(L, OP_DIV, rn_float(num_double(x)), y, out);
    if (rn_name_is(name, "modulo"))
        return rn_binary(L, OP_MOD, x, y, out);

    bool div = rn_name_is(name, "div");
    bool rem = rn_name_is(name, "remainder");
    Value q, r;
    if (x.type == RN_FLOAT || y.type == RN_FLOAT) {
        double a = num_double(x), b = num_double(y);
        if (b == 0.0) return rn_fail(L, RN_ZERO_DIVISION, "divided by 0");
        if (div) return num_double_int(L, floor(a / b), out);

        /* divmod obtains its quotient from the remainder. Flooring a / b
         * would give 10 for 1.0.divmod(0.1), where Ruby returns 9. */
        double mod = fmod(a, b);
        if (rem) {
            *out = rn_float(mod);
            return true;
        }
        double quotient = round((a - mod) / b);
        if (mod != 0.0 && (mod < 0) != (b < 0)) {
            quotient -= 1;
            mod += b;
        }
        if (!num_double_int(L, quotient, &q)) return false;
        r = rn_float(mod);
    } else {
        if (div) return rn_binary(L, OP_DIV, x, y, out);
        if (!rn_binary(L, OP_MOD, x, y, &r)) return false;
        if (rem) {
            if (num_cmp(r, rn_int(0)) && (num_cmp(x, rn_int(0)) < 0) != (num_cmp(y, rn_int(0)) < 0))
                return rn_binary(L, OP_SUB, r, y, out);
            *out = r;
            return true;
        }
        if (!rn_binary(L, OP_DIV, x, y, &q)) return false;
    }
    return extra_pair(L, q, r, out);
}

static bool gcd_lcm(rn_State *L, String *name, Value x, Value y, Value *out)
{
    if (!num_is_int(y)) return rn_fail(L, RN_TYPE, "not an integer");
    if (num_cmp(x, rn_int(0)) < 0 && !rn_unary(L, OP_NEG, x, &x)) return false;
    if (num_cmp(y, rn_int(0)) < 0 && !rn_unary(L, OP_NEG, y, &y)) return false;
    Value a = x, b = y, lcm = rn_int(0);
    while (num_cmp(b, rn_int(0))) {
        Value r;
        if (!rn_charge(L, 1) || !rn_binary(L, OP_MOD, a, b, &r)) return false;
        a = b;
        b = r;
    }
    if (rn_name_is(name, "gcd")) {
        *out = a;
        return true;
    }
    if (num_cmp(a, rn_int(0)) &&
        (!rn_binary(L, OP_DIV, x, a, &lcm) || !rn_binary(L, OP_MUL, lcm, y, &lcm)))
        return false;
    if (rn_name_is(name, "gcdlcm")) return extra_pair(L, a, lcm, out);
    *out = lcm;
    return true;
}

static bool extra_digits(rn_State *L, Value x, Value base, Value *out)
{
    if (base.type == RN_FLOAT && !num_double_int(L, base.as.f, &base)) return false;
    if (!num_is_int(base)) return rn_fail(L, RN_TYPE, "expected integer radix");
    if (num_cmp(base, rn_int(2)) < 0) return rn_fail(L, RN_ARGUMENT, "invalid radix");
    if (num_cmp(x, rn_int(0)) < 0) return rn_fail(L, RN_RANGE, "out of domain");
    Array *array = rn_array(L, 1);
    if (!array) return false;
    do {
        Value digit;
        if (!rn_charge(L, 1) || !rn_binary(L, OP_MOD, x, base, &digit) ||
            !rn_array_push(L, array, digit) || !rn_binary(L, OP_DIV, x, base, &x))
            return false;
    } while (num_cmp(x, rn_int(0)));
    *out = rn_obj(RN_ARRAY, array);
    return true;
}

static bool bit_length(rn_State *L, Value x, Value *out)
{
    uint32_t small[2];
    NumView n = num_view(x, small);
    size_t bits = 0;
    if (n.len) {
        bits = (n.len - 1) * 32;
        uint32_t top = n.limbs[n.len - 1];
        for (uint32_t word = top; word; word >>= 1) bits++;
        /* Negative powers of two need one less bit after sign extension. */
        if (n.neg && !(top & (top - 1))) {
            if (!rn_charge(L, n.len)) return false;
            size_t i = 0;
            while (i < n.len - 1 && n.limbs[i] == 0) i++;
            if (i == n.len - 1) bits--;
        }
    }
    *out = rn_int((int64_t)bits);
    return true;
}

/* Starting above sqrt(n), integer Newton steps decrease strictly until
 * they land on floor(sqrt(n)). No rounding through a floating type. */
bool num_sqrt(rn_State *L, Value n, Value *out)
{
    if (n.type == RN_FLOAT && !num_double_int(L, n.as.f, &n)) return false;
    if (!num_is_int(n)) return rn_fail(L, RN_TYPE, "expected integer");
    if (num_cmp(n, rn_int(0)) < 0) return rn_fail(L, RN_RANGE, "negative square root");
    if (n.type == RN_INTEGER && n.as.i <= 1) {
        *out = n;
        return true;
    }
    Value bits, x;
    if (!bit_length(L, n, &bits) ||
        !rn_binary(L, OP_SHL, rn_int(1), rn_int((bits.as.i + 1) / 2), &x))
        return false;
    for (;;) {
        Value y;
        if (!rn_charge(L, 1) ||
            !rn_binary(L, OP_DIV, n, x, &y) ||
            !rn_binary(L, OP_ADD, x, y, &y) ||
            !rn_binary(L, OP_SHR, y, rn_int(1), &y)) return false;
        if (num_cmp(y, x) >= 0) {
            *out = x;
            return true;
        }
        x = y;
    }
}

static bool bounds(rn_State *L, Value x, bool clamp, int argc, const Value *argv, Value *out)
{
    Value lo, hi;
    if (argc == 2) {
        lo = argv[0];
        hi = argv[1];
    } else if (clamp && argc == 1 && argv[0].type == RN_RANGE_VALUE) {
        const Range *r = argv[0].as.range;
        if (r->exclusive && r->end.type != RN_NIL)
            return rn_fail(L, RN_ARGUMENT, "cannot clamp with an exclusive range");
        lo = r->start;
        hi = r->end;
    } else return rn_fail(L, RN_ARGUMENT, "expected two numeric bounds");
    if ((!rn_isnum(lo) && !(clamp && lo.type == RN_NIL)) ||
        (!rn_isnum(hi) && !(clamp && hi.type == RN_NIL)))
        return rn_fail(L, RN_ARGUMENT, "invalid numeric bound");
    Value cmp;
    if (clamp && lo.type != RN_NIL && hi.type != RN_NIL) {
        if (!rn_binary(L, OP_CMP, lo, hi, &cmp)) return false;
        if (cmp.type != RN_INTEGER || cmp.as.i > 0)
            return rn_fail(L, RN_ARGUMENT, "invalid bounds");
    }
    Value ends[] = {lo, hi};
    for (int i = 0; i < 2; ++i) {
        if (ends[i].type == RN_NIL) continue;
        if (!rn_binary(L, OP_CMP, x, ends[i], &cmp)) return false;
        if (cmp.type != RN_INTEGER) return rn_fail(L, RN_ARGUMENT, "comparison failed");
        if (cmp.as.i == (i ? 1 : -1)) {
            *out = clamp ? ends[i] : rn_bool(false);
            return true;
        }
    }
    *out = clamp ? x : rn_bool(true);
    return true;
}

static bool index_int(rn_State *L, Value *index)
{
    if (index->type == RN_FLOAT) return num_double_int(L, index->as.f, index);
    return num_is_int(*index) || rn_fail(L, RN_TYPE, "expected integer index");
}

static bool extra_slice(rn_State *L, Value x, int argc, const Value *argv, Value *out)
{
    Value start = argv[0], len = argc == 1 ? rn_int(1) : argv[1];
    if (argc == 1 && start.type == RN_RANGE_VALUE) {
        const Range *r = start.as.range;
        start = r->start;
        if (!index_int(L, &start)) return false;
        len = rn_int(-1);
        if (r->end.type != RN_NIL) {
            Value end = r->end;
            if (!index_int(L, &end) || !rn_binary(L, OP_SUB, end, start, &len))
                return false;
            if (!r->exclusive && num_cmp(len, rn_int(0)) >= 0 &&
                !rn_binary(L, OP_ADD, len, rn_int(1), &len)) return false;
        }
    } else if (!index_int(L, &start) || !index_int(L, &len)) return false;

    /* Bits below index zero are all zero. Avoid a large left shift if
     * the entire requested slice is below the low bit. */
    if (len.type == RN_INTEGER && (len.as.i == 0 || (len.as.i > 0 &&
        num_cmp(start, rn_int(-len.as.i)) <= 0))) {
        *out = rn_int(0);
        return true;
    }
    Value shifted;
    if (!rn_binary(L, OP_SHR, x, start, &shifted)) return false;
    size_t bits = shifted.type == RN_BIGINT ? shifted.as.big->len * 32 : 63;
    if (num_cmp(len, rn_int(0)) < 0 || (num_cmp(shifted, rn_int(0)) >= 0 &&
        num_cmp(len, rn_int((int64_t)bits)) >= 0)) {
        *out = shifted;
        return true;
    }
    Value mask;
    return rn_binary(L, OP_SHL, rn_int(1), len, &mask) &&
           rn_binary(L, OP_SUB, mask, rn_int(1), &mask) &&
           rn_binary(L, OP_AND, shifted, mask, out);
}

static bool power_mod(rn_State *L, Value x, Value exponent, Value mod, Value *out)
{
    if (!num_is_int(exponent) || !num_is_int(mod))
        return rn_fail(L, RN_TYPE, "expected integer exponent and modulus");
    uint32_t small[2];
    NumView e = num_view(exponent, small);
    if (e.neg) return rn_fail(L, RN_RANGE, "negative exponent with modulus");
    Value r;
    if (!rn_binary(L, OP_MOD, rn_int(1), mod, &r)) return false;
    if (e.len && !rn_binary(L, OP_MOD, x, mod, &x)) return false;
    for (size_t i = 0; i < e.len; i++) {
        uint32_t word = e.limbs[i];
        for (unsigned j = 0; j < 32; j++, word >>= 1) {
            if (!rn_charge(L, 1)) return false;
            if ((word & 1) && (!rn_binary(L, OP_MUL, x, r, &r) ||
                               !rn_binary(L, OP_MOD, r, mod, &r))) return false;
            if (i + 1 == e.len && word < 2) break;
            if (!rn_binary(L, OP_MUL, x, x, &x) ||
                !rn_binary(L, OP_MOD, x, mod, &x)) return false;
        }
    }
    *out = r;
    return true;
}

bool num_extra_method(RN_METHOD_ARGS)
{
    (void)block;
    if (!rn_isnum(recv)) return false;
    if (rn_name_is(name, "between?") || rn_name_is(name, "clamp"))
        return bounds(L, recv, name->len == 5, argc, argv, out);
    if (rn_name_is(name, "coerce")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        Value other = argv[0];
        if (!rn_isnum(other)) return rn_fail(L, RN_TYPE, "expected numeric argument");
        if (num_is_int(other) && num_is_int(recv)) return extra_pair(L, other, recv, out);
        return extra_pair(L, rn_float(num_double(other)), rn_float(num_double(recv)), out);
    }
    if (rn_name_is(name, "div") || rn_name_is(name, "modulo") ||
        rn_name_is(name, "divmod") || rn_name_is(name, "remainder") ||
        rn_name_is(name, "fdiv")) {
        if (argc == 1) return division(L, name, recv, argv[0], out);
    } else if (!num_is_int(recv)) return false;
    else if (rn_name_is(name, "gcd") || rn_name_is(name, "lcm") || rn_name_is(name, "gcdlcm")) {
        if (argc == 1) return gcd_lcm(L, name, recv, argv[0], out);
    } else if (rn_name_is(name, "bit_length")) {
        if (argc == 0) return bit_length(L, recv, out);
    } else if (rn_name_is(name, "digits")) {
        if (argc == 0 || argc == 1) return extra_digits(L, recv, argc ? argv[0] : rn_int(10), out);
    } else if (rn_name_is(name, "pow")) {
        if (argc == 1) return rn_binary(L, OP_POW, recv, argv[0], out);
        if (argc == 2) return power_mod(L, recv, argv[0], argv[1], out);
    } else if (rn_name_is(name, "[]")) {
        if (argc == 1 || argc == 2) return extra_slice(L, recv, argc, argv, out);
    } else if (rn_name_is(name, "allbits?") || rn_name_is(name, "anybits?") ||
               rn_name_is(name, "nobits?")) {
        if (argc == 1) {
            Value mask = argv[0], bits;
            if (!index_int(L, &mask) || !rn_binary(L, OP_AND, recv, mask, &bits)) return false;
            if (rn_name_is(name, "allbits?")) *out = rn_bool(num_cmp(bits, mask) == 0);
            else *out = rn_bool((num_cmp(bits, rn_int(0)) == 0) == rn_name_is(name, "nobits?"));
            return true;
        }
    } else return false;
    return rn_fail(L, RN_ARGUMENT, "wrong number of arguments");
}
