#include "format.h"
#include "../api/api.h"
#include "../numeric/num.h"
#include <float.h>

/* Version 1. Never encode an in-memory enum for values or copy a C struct.
 * Opcode numbers are versioned with the instruction format. */
static const uint8_t bc_header[] = { 'R', 'N', 'Y', 'B', 1, 0, 0, 0 };
enum { BC_MAX_BYTES = 64 * 1024 * 1024, BC_INSN = 12, BC_TRAILER = 8 };
enum {
    BC_NIL, BC_FALSE, BC_TRUE, BC_INT, BC_FLOAT, BC_STRING, BC_SYMBOL,
    BC_BIG_POS, BC_BIG_NEG, BC_FUNCTION, BC_OBJECT_CLASS, BC_SOURCE, BC_FROZEN
};

_Static_assert(sizeof(double) == 8 && DBL_MANT_DIG == 53 &&
               DBL_MAX_EXP == 1024 && FLT_RADIX == 2,
               "Rubynho bytecode requires binary64 doubles");

static void bc_pack(uint8_t *dst, uint64_t n, unsigned width)
{
    for (unsigned i = 0; i < width; ++i) {
        dst[i] = (uint8_t)n;
        n >>= 8;
    }
}

static uint64_t bc_unpack(const uint8_t *src, unsigned width)
{
    uint64_t n = 0;
    while (width) n = (n << 8) | src[--width];
    return n;
}

typedef struct {
    rn_State *L;
    rn_DumpWriter write;
    void *data;
    const String *source;
    size_t total, used;
    uint64_t checksum;
    uint8_t buffer[1024];
} BcWriter;

static bool bc_flush(BcWriter *w)
{
    if (!w->used) return true;
    rn_State *L = w->L;
    if (!rn_charge(L, 1 + w->used / 64)) return false;
    w->checksum = rn_string_hash_extend(w->checksum, (const char *)w->buffer, w->used);
    size_t base = L->base, top = L->top;
    L->base = top;
    L->writing = true;
    bool ok = w->write(w->data, w->buffer, w->used);
    L->writing = false;
    L->base = base;
    L->top = top;
    w->used = 0;
    if (!ok) return rn_fail(L, RN_API, "bytecode writer failed");
    return L->status == RN_OK && rn_charge(L, 0);
}

static bool bc_put(BcWriter *w, const void *data, size_t len)
{
    if (len > BC_MAX_BYTES - w->total)
        return rn_fail(w->L, RN_LIMIT, "bytecode size limit exceeded");
    w->total += len;
    const uint8_t *p = data;
    while (len) {
        if (w->used == sizeof w->buffer && !bc_flush(w)) return false;
        size_t chunk = sizeof w->buffer - w->used;
        if (chunk > len) chunk = len;
        memcpy(w->buffer + w->used, p, chunk);
        w->used += chunk;
        p += chunk;
        len -= chunk;
    }
    return true;
}

static bool bc_word(BcWriter *w, uint64_t value, unsigned width)
{
    uint8_t bytes[8];
    bc_pack(bytes, value, width);
    return bc_put(w, bytes, width);
}

static bool bc_string(BcWriter *w, const String *s)
{
    if (!s || s->len > UINT32_MAX)
        return rn_fail(w->L, RN_BYTECODE, "invalid bytecode string");
    return bc_word(w, s->len, 4) && bc_put(w, s->data, s->len);
}

static bool bc_function(BcWriter *w, const Function *f, unsigned depth);

static bool bc_constant(BcWriter *w, Value v, unsigned depth)
{
    switch (v.type) {
    case RN_NIL: return bc_word(w, BC_NIL, 1);
    case RN_BOOL: return bc_word(w, v.as.boolean ? BC_TRUE : BC_FALSE, 1);
    case RN_INTEGER:
        return bc_word(w, BC_INT, 1) && bc_word(w, (uint64_t)v.as.i, 8);
    case RN_FLOAT: {
        uint64_t bits;
        memcpy(&bits, &v.as.f, sizeof bits);
        return bc_word(w, BC_FLOAT, 1) && bc_word(w, bits, 8);
    }
    case RN_STRING:
        if (v.as.str == w->source) return bc_word(w, BC_SOURCE, 1);
        return bc_word(w, v.as.str->frozen ? BC_FROZEN : BC_STRING, 1) &&
               bc_string(w, v.as.str);
    case RN_SYMBOL:
        return bc_word(w, BC_SYMBOL, 1) && bc_string(w, v.as.str);
    case RN_BIGINT: {
        const BigInt *n = v.as.big;
        if (!bc_word(w, n->neg ? BC_BIG_NEG : BC_BIG_POS, 1) ||
            !bc_word(w, n->len, 4)) return false;
        for (size_t i = 0; i < n->len; ++i)
            if (!bc_word(w, n->limbs[i], 4)) return false;
        return true;
    }
    case RN_FUNCTION:
        return bc_word(w, BC_FUNCTION, 1) && bc_function(w, v.as.fn, depth + 1);
    case RN_CLASS:
        if (v.as.klass == w->L->object_class) return bc_word(w, BC_OBJECT_CLASS, 1);
        break;
    default: break;
    }
    return rn_fail(w->L, RN_BYTECODE, "unsupported bytecode constant");
}

static bool bc_function(BcWriter *w, const Function *f, unsigned depth)
{
    if (depth >= RN_PARSE_DEPTH || f->count > UINT32_MAX || f->const_count > UINT32_MAX)
        return rn_fail(w->L, RN_LIMIT, "function exceeds bytecode limits");
    if (f->source != w->source)
        return rn_fail(w->L, RN_BYTECODE, "inconsistent function source");
    unsigned flags = (unsigned)f->block | (unsigned)f->captures << 1 |
                     (unsigned)f->has_rest << 2 | (unsigned)f->keywords << 3 |
                     (unsigned)f->keyword_required << 4 | (unsigned)f->reject_keywords << 5;
    if (!bc_string(w, f->name) || !bc_word(w, flags, 1) ||
        !bc_word(w, f->locals, 4) || !bc_word(w, f->arity, 4) ||
        !bc_word(w, f->min_arity, 4) || !bc_word(w, f->post_count, 4) ||
        !bc_word(w, f->count, 4) || !bc_word(w, f->const_count, 4)) return false;
    for (size_t i = 0; i < f->count; ++i) {
        Insn ins = f->code[i];
        uint8_t bytes[BC_INSN] = { ins.op, ins.flags };
        bc_pack(bytes + 2, ins.b, 2);
        bc_pack(bytes + 4, ins.a, 4);
        bc_pack(bytes + 8, ins.line, 4);
        if (!bc_put(w, bytes, sizeof bytes)) return false;
    }
    for (size_t i = 0; i < f->const_count; ++i)
        if (!bc_constant(w, f->constants[i], depth)) return false;
    return true;
}

bool rn_dump(rn_State *L, int index, rn_DumpWriter writer, void *data)
{
    if (!L || !rn_begin_call(L)) return false;
    const Value *v = rn_api_at(L, index);
    bool ok = false;
    if (!writer || !v) rn_fail(L, RN_API, "invalid bytecode dump arguments");
    else if (v->type != RN_FUNCTION) rn_fail(L, RN_TYPE, "expected a compiled function");
    else if (rn_charge(L, 0)) {
        BcWriter w = { .L=L, .write=writer, .data=data, .source=v->as.fn->source,
                       .checksum=rn_string_hash("", 0) };
        ok = bc_put(&w, bc_header, sizeof bc_header) && bc_string(&w, w.source) &&
             bc_function(&w, v->as.fn, 0) && bc_flush(&w) &&
             bc_word(&w, w.checksum, BC_TRAILER) && bc_flush(&w);
    }
    --L->busy;
    return ok;
}

typedef struct {
    rn_State *L;
    const uint8_t *next;
    size_t left;
    String *source;
} BcReader;

static const uint8_t *bc_take(BcReader *r, size_t n)
{
    if (n > r->left) {
        rn_fail(r->L, RN_BYTECODE, "truncated bytecode");
        return NULL;
    }
    const uint8_t *bytes = r->next;
    r->next += n;
    r->left -= n;
    return bytes;
}

static String *bc_read_string(BcReader *r, bool name)
{
    const uint8_t *length = bc_take(r, 4);
    if (!length) return NULL;
    size_t len = (uint32_t)bc_unpack(length, 4);
    const uint8_t *bytes = bc_take(r, len);
    if (!bytes) return NULL;
    if (name && memchr(bytes, 0, len)) {
        rn_fail(r->L, RN_BYTECODE, "NUL in bytecode name");
        return NULL;
    }
    return rn_string(r->L, (const char *)bytes, len);
}

static Function *bc_read_function(BcReader *r, unsigned depth);

static bool bc_read_constant(BcReader *r, unsigned depth, Value *out)
{
    const uint8_t *p = bc_take(r, 1);
    if (!p) return false;
    unsigned tag = *p;
    switch (tag) {
    case BC_NIL: *out = rn_nil(); return true;
    case BC_FALSE: case BC_TRUE: *out = rn_bool(tag == BC_TRUE); return true;
    case BC_OBJECT_CLASS: *out = rn_obj(RN_CLASS, r->L->object_class); return true;
    case BC_SOURCE: *out = rn_obj(RN_STRING, r->source); return true;
    case BC_INT: case BC_FLOAT: {
        p = bc_take(r, 8);
        if (!p) return false;
        uint64_t n = bc_unpack(p, 8);
        if (tag == BC_INT) {
            *out = rn_int(n <= INT64_MAX ? (int64_t)n : -1 - (int64_t)~n);
        } else {
            if ((n & UINT64_C(0x7fffffffffffffff)) > UINT64_C(0x7ff0000000000000))
                return rn_fail(r->L, RN_BYTECODE, "invalid floating point literal");
            *out = rn_float(0);
            memcpy(&out->as.f, &n, sizeof n);
        }
        return true;
    }
    case BC_STRING: case BC_FROZEN: case BC_SYMBOL: {
        String *s = bc_read_string(r, false);
        if (!s) return false;
        s->frozen = tag != BC_STRING;
        *out = rn_obj(tag == BC_SYMBOL ? RN_SYMBOL : RN_STRING, s);
        return true;
    }
    case BC_BIG_NEG: case BC_BIG_POS: {
        p = bc_take(r, 4);
        if (!p) return false;
        size_t count = (uint32_t)bc_unpack(p, 4);
        if (count < 2 || count > NUM_MAX_LIMBS || count > r->left / 4)
            return rn_fail(r->L, RN_BYTECODE, "invalid integer size");
        p = bc_take(r, count * 4);
        if (!p) return false;
        BigInt *n = num_alloc(r->L, count);
        if (!n) return false;
        for (size_t i = 0; i < count; ++i)
            n->limbs[i] = (uint32_t)bc_unpack(p + 4 * i, 4);
        *out = num_finish(n, count, tag == BC_BIG_NEG);
        if (out->type != RN_BIGINT || n->len != count)
            return rn_fail(r->L, RN_BYTECODE, "noncanonical integer");
        return true;
    }
    case BC_FUNCTION: {
        Function *child = bc_read_function(r, depth + 1);
        if (!child) return false;
        *out = rn_obj(RN_FUNCTION, child);
        return true;
    }
    default: return rn_fail(r->L, RN_BYTECODE, "unknown constant tag");
    }
}

/* No safepoints during decoding. Keep counts of initialized elements and
 * capacities of owned buffers accurate even on a partial read or OOM. */
static Function *bc_read_function(BcReader *r, unsigned depth)
{
    rn_State *L = r->L;
    if (depth >= RN_PARSE_DEPTH) {
        rn_fail(L, RN_BYTECODE, "excessive bytecode nesting");
        return NULL;
    }
    String *name = bc_read_string(r, true);
    if (!name) return NULL;
    const uint8_t *h = bc_take(r, 25);
    if (!h) return NULL;
    unsigned flags = h[0];
    size_t code = (uint32_t)bc_unpack(h + 17, 4);
    size_t constants = (uint32_t)bc_unpack(h + 21, 4);
    if (!name->len || flags > 63 || !code || code > r->left / BC_INSN ||
        constants > r->left - code * BC_INSN ||
        code > SIZE_MAX / sizeof(Insn) || constants > SIZE_MAX / sizeof(Value)) {
        rn_fail(L, RN_BYTECODE, "invalid function header");
        return NULL;
    }
    if (!rn_charge(L, 1 + code + constants)) return NULL;
    Function *f = rn_alloc_obj(L, RN_FUNCTION, sizeof *f);
    if (!f) return NULL;
    f->name = name;
    f->source = r->source;
    f->block = (flags & 1) != 0;
    f->captures = (flags & 2) != 0;
    f->has_rest = (flags & 4) != 0;
    f->keywords = (flags & 8) != 0;
    f->keyword_required = (flags & 16) != 0;
    f->reject_keywords = (flags & 32) != 0;
    f->locals = (uint32_t)bc_unpack(h + 1, 4);
    f->arity = (uint32_t)bc_unpack(h + 5, 4);
    f->min_arity = (uint32_t)bc_unpack(h + 9, 4);
    f->post_count = (uint32_t)bc_unpack(h + 13, 4);
    f->code = rn_resize(L, NULL, 0, code * sizeof(Insn));
    if (!f->code) return NULL;
    f->capacity = f->count = code;
    const uint8_t *p = bc_take(r, code * BC_INSN);
    if (!p) return NULL;
    for (size_t i = 0; i < code; ++i, p += BC_INSN) {
        f->code[i] = (Insn){ p[0], p[1], (uint16_t)bc_unpack(p + 2, 2),
                             (uint32_t)bc_unpack(p + 4, 4), (uint32_t)bc_unpack(p + 8, 4) };
    }
    if (constants) {
        f->constants = rn_resize(L, NULL, 0, constants * sizeof(Value));
        if (!f->constants) return NULL;
        f->const_capacity = constants;
        while (f->const_count < constants) {
            if (!bc_read_constant(r, depth, &f->constants[f->const_count])) return NULL;
            ++f->const_count;
        }
    }
    return f;
}

static Function *bc_decode(rn_State *L, const uint8_t *bytes, size_t len)
{
    if (len < sizeof bc_header + BC_TRAILER ||
        memcmp(bytes, bc_header, sizeof bc_header) != 0) {
        rn_fail(L, RN_BYTECODE, "unknown bytecode format or version");
        return NULL;
    }
    len -= BC_TRAILER;
    if (!rn_charge(L, 1 + len / 64)) return NULL;
    if (rn_string_hash((const char *)bytes, len) != bc_unpack(bytes + len, BC_TRAILER)) {
        rn_fail(L, RN_BYTECODE, "bytecode checksum mismatch");
        return NULL;
    }
    BcReader reader = { .L=L, .next=bytes + sizeof bc_header, .left=len - sizeof bc_header };
    reader.source = bc_read_string(&reader, true);
    if (!reader.source) return NULL;
    Function *f = bc_read_function(&reader, 0);
    if (!f) return NULL;
    if (reader.left) {
        rn_fail(L, RN_BYTECODE, "trailing bytecode data");
        return NULL;
    }
    return rn_verify_bytecode(L, f) ? f : NULL;
}

rn_Status rn_loadbytecode(rn_State *L, const void *bytes, size_t len)
{
    if (!L) return RN_API;
    if (!rn_begin_call(L)) return L->status;
    size_t top = L->top;
    if (!bytes) rn_fail(L, RN_API, "null bytecode");
    else if (len > BC_MAX_BYTES) rn_fail(L, RN_LIMIT, "bytecode size limit exceeded");
    else if (L->top >= RN_STACK_MAX) rn_fail(L, RN_LIMIT, "stack limit exceeded");
    else if (rn_charge(L, 0)) {
        Function *f = bc_decode(L, bytes, len);
        L->top = top;
        if (!f && L->status == RN_OK) rn_fail(L, RN_BYTECODE, "invalid bytecode");
        if (f && L->status == RN_OK) rn_push(L, rn_obj(RN_FUNCTION, f));
    }
    --L->busy;
    return L->status;
}
