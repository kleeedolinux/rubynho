#include "core.h"
#include "numeric/num.h"
#include <float.h>

static bool yield_number(rn_State *L, Value block, Value x)
{
    Value ignored;
    return rn_charge(L, 1) && rn_call_proc(L, block, 1, &x, &ignored);
}

/* Compute distances in unsigned arithmetic, even across the sign boundary.
 * Only add the signed stride when the next value is within the closed range. */
static bool small_steps(rn_State *L, Value block, int64_t x, int64_t end, int64_t by, bool exclusive)
{
    if (by > 0 ? x > end : x < end) return true;
    uint64_t distance = by > 0 ? (uint64_t)end - (uint64_t)x
                               : (uint64_t)x - (uint64_t)end;
    if (exclusive) {
        if (!distance) return true;
        --distance;
    }
    uint64_t stride = by > 0 ? (uint64_t)by : UINT64_C(0) - (uint64_t)by;
    for (;;) {
        if (!yield_number(L, block, rn_int(x))) return false;
        if (distance < stride) return true;
        distance -= stride;
        x += by;
    }
}

/* The block can mutate its original options hash. Keep the extracted limits
 * and the current arbitrary-precision counter rooted across callbacks. */
static bool wide_steps(rn_State *L, Value block, Value x, Value end, Value by, bool exclusive)
{
    int sign = rn_numeric_compare(by, rn_int(0));
    size_t top = L->top;
    if (!rn_push(L, x) || !rn_push(L, end) || !rn_push(L, by)) {
        L->top = top;
        return false;
    }
    bool ok = true;
    for (;;) {
        if (x.type == RN_BIGINT && end.type == RN_BIGINT && !rn_charge(L, x.as.big->len)) {
            ok = false;
            break;
        }
        int cmp = end.type == RN_NIL ? -sign : rn_numeric_compare(x, end);
        if (cmp != -sign && (exclusive || cmp != 0)) break;
        L->stack[top] = x;
        ok = yield_number(L, block, x);
        if (!ok || cmp == 0) break;
        ok = rn_binary(L, OP_ADD, x, by, &x);
        if (!ok) break;
    }
    L->top = top;
    return ok;
}

/* Derive each term from the starting point to avoid repeated rounding.
 * Permit up to half a step of error in the last index, then clamp the term. */
static bool float_steps(rn_State *L, Value block, Value x, Value end, Value by, bool exclusive)
{
    double first = num_double(x), step = num_double(by);
    double last = end.type == RN_NIL ? copysign(INFINITY, step) : num_double(end);
    if (isnan(first) || isnan(last) || isnan(step))
        return rn_fail(L, RN_ARGUMENT, "NaN in numeric step");
    if (step > 0 ? first > last : first < last) return true;
    if (exclusive && first == last) return true;
    if (isinf(step) || first == last) return yield_number(L, block, rn_float(first));
    double n = (last - first) / step;
    if (isinf(n) && isfinite(first) && isfinite(last))
        n = last / step - first / step;
    double error = (fabs(first) + fabs(last) + fabs(last - first)) / fabs(step) * DBL_EPSILON;
    double final_index = floor(n + fmin(error, 0.5));
    for (uint64_t i = 0; (double)i <= final_index; i++) {
        double v = first + (double)i * step;
        if (isinf(v) && isfinite(first)) v = fma((double)i, step, first);
        if (step > 0 ? v >= last : v <= last)
            return exclusive || yield_number(L, block, rn_float(last));
        if (!yield_number(L, block, rn_float(v))) return false;
        if (i == UINT64_MAX) return rn_fail(L, RN_LIMIT, "numeric step index exhausted");
    }
    return true;
}

static bool step_args(rn_State *L, int argc, const Value *argv, Value *end, Value *by)
{
    Hash *opts = argc && argv[argc - 1].type == RN_HASH ? argv[--argc].as.hash : NULL;
    if (argc > 2) return rn_fail(L, RN_ARGUMENT, "expected 0..2 arguments to step");
    *end = argc > 0 ? argv[0] : rn_nil();
    *by = argc > 1 ? argv[1] : rn_nil();
    if (opts) {
        for (size_t i = 0; i < opts->len; i++) {
            if (!rn_charge(L, 1)) return false;
            Value key = opts->entries[i].key;
            if (key.type == RN_SYMBOL && rn_name_is(key.as.str, "to") && !argc)
                *end = opts->entries[i].value;
            else if (key.type == RN_SYMBOL && rn_name_is(key.as.str, "by") && argc < 2)
                *by = opts->entries[i].value;
            else return rn_fail(L, RN_ARGUMENT, "unknown or duplicate step argument");
        }
    }
    if (by->type == RN_NIL) *by = rn_int(1);
    return true;
}

bool rn_core_steps(rn_State *L, Value block, Value first, Value end, Value by, bool exclusive)
{
    if (!rn_isnum(first) || !rn_isnum(by) || (end.type != RN_NIL && !rn_isnum(end)))
        return rn_fail(L, RN_TYPE, "numeric step arguments required");
    if (rn_numeric_compare(by, rn_int(0)) == 0)
        return rn_fail(L, RN_ARGUMENT, "step can't be 0");
    if (block.type == RN_NIL) return rn_fail(L, RN_RUNTIME, "step requires a block");
    if (first.type == RN_INTEGER && end.type == RN_INTEGER && by.type == RN_INTEGER)
        return small_steps(L, block, first.as.i, end.as.i, by.as.i, exclusive);
    if (first.type == RN_FLOAT || end.type == RN_FLOAT || by.type == RN_FLOAT)
        return float_steps(L, block, first, end, by, exclusive);
    return wide_steps(L, block, first, end, by, exclusive);
}

bool rn_core_iterations(RN_METHOD_ARGS)
{
    if (rn_name_is(name, "loop")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "loop takes no arguments");
        Value ignored;
        /* break and non-local return propagate to the VM's send site. */
        while (rn_charge(L, 1) && rn_call_proc(L, block, 0, NULL, &ignored)) {}
        if (L->status == RN_INDEX && L->pending_exception.type == RN_OBJECT &&
            rn_name_is(L->pending_exception.as.instance->klass->name, "StopIteration")) {
            rn_clearerror(L);
            *out = rn_nil();
            return true;
        }
        return false;
    }
    if (!rn_isnum(recv)) return false;
    Value end, by = rn_int(1);
    if (rn_name_is(name, "step")) {
        *out = recv;
        if (!step_args(L, argc, argv, &end, &by)) return false;
        if (block.type == RN_NIL) return rn_core_step_enum(L, recv, end, by, false, out);
        return rn_core_steps(L, block, recv, end, by, false);
    }
    if (recv.type == RN_FLOAT) return false;
    if (rn_name_is(name, "times")) {
        if (argc) return rn_fail(L, RN_ARGUMENT, "times takes no arguments");
        *out = recv;
        if (block.type == RN_NIL) return rn_core_step_enum(L, rn_int(0), recv, by, true, out);
        return rn_core_steps(L, block, rn_int(0), recv, by, true);
    }
    if (rn_name_is(name, "downto")) by = rn_int(-1);
    else if (!rn_name_is(name, "upto")) return false;
    if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one iteration limit");
    if (block.type == RN_NIL) return rn_core_step_enum(L, recv, argv[0], by, false, out);
    if (!rn_isnum(argv[0])) return rn_fail(L, RN_ARGUMENT, "invalid iteration limit");
    *out = recv;
    /* Unlike step, upto and downto keep yielding integers at float bounds. */
    if (argv[0].type == RN_FLOAT) return wide_steps(L, block, recv, argv[0], by, false);
    return rn_core_steps(L, block, recv, argv[0], by, false);
}
