#include "str.h"
#include "core/sequence.h"

/* The caller roots the receiver and block. Newly sliced strings also need
 * a root until the VM returns from the callback, including on unwind. */
bool rn_str_emit(rn_State *L, Array *a, Value block, Value item) {
    if (L->status != RN_OK) return false;
    if (a) return rn_array_push(L, a, item);
    Value ignored;
    size_t top = L->top;
    if (!rn_push(L, item)) return false;
    bool ok = rn_call_proc(L, block, 1, &item, &ignored);
    L->top = top;
    return ok;
}

static size_t newline(const char *s, size_t n) {
    if (n && s[0] == '\n') return 1;
    return n >= 2 && s[0] == '\r' && s[1] == '\n' ? 2 : 0;
}

/* The empty separator requests paragraphs. Include the first two newlines
 * in the paragraph, skip the rest and keep isolated newlines as text. */
static size_t paragraph(const char *s, size_t n, bool chomp, size_t *length) {
    for (size_t i = 0; i < n; ) {
        size_t first = newline(s + i, n - i);
        if (!first) {
            /* In paragraph mode Ruby consumes a stray CR together
             * with its lookahead, including a second stray CR. */
            i += s[i] == '\r' && n - i > 1 ? 2 : 1;
            continue;
        }
        size_t end = i + first, second = newline(s + end, n - end);
        if (second) {
            end += second;
            *length = chomp ? i : end;
            size_t extra;
            while ((extra = newline(s + end, n - end)) != 0) end += extra;
            return end;
        }
        i = end;
    }
    *length = n;
    return n;
}

static bool lines(rn_State *L, Value recv, int argc, const Value *argv,
                  Array *a, Value block) {
    bool chomp = false;
    if (argc && argv[argc - 1].type == RN_HASH) {
        Hash *opts = argv[--argc].as.hash;
        if (opts->len) {
            Value key = opts->entries[0].key;
            if (opts->len != 1 || key.type != RN_SYMBOL || !rn_name_is(key.as.str, "chomp"))
                return rn_fail(L, RN_ARGUMENT, "unknown keyword for lines");
            chomp = rn_truthy(opts->entries[0].value);
        }
    }
    if (argc > 1) return rn_fail(L, RN_ARGUMENT, "expected at most one separator");
    if (argc && argv[0].type == RN_NIL) return rn_str_emit(L, a, block, recv);
    if (argc && argv[0].type != RN_STRING) return rn_fail(L, RN_TYPE, "expected a String separator");
    const char *sep = argc ? argv[0].as.str->data : "\n";
    size_t m = argc ? argv[0].as.str->len : 1;
    const char *s = recv.as.str->data;
    size_t n = recv.as.str->len;
    while (n) {
        size_t len = n, step = n;
        if (!m) {
            step = paragraph(s, n, chomp, &len);
        } else {
            const char *hit = m == 1 ? memchr(s, (unsigned char)*sep, n)
                                     : rn_str_find(L, s, n, sep, m);
            if (L->status != RN_OK) return false;
            if (hit) {
                step = (size_t)(hit - s) + m;
                len = chomp ? step - m : step;
                if (chomp && m == 1 && *sep == '\n' && len && s[len - 1] == '\r') --len;
            }
        }
        if (!rn_str_emit(L, a, block, rn_str(L, s, len))) return false;
        s += step;
        n -= step;
    }
    return true;
}

bool rn_str_iter(RN_METHOD_ARGS) {
    if (recv.type != RN_STRING) return false;
    bool bytes = rn_name_is(name, "bytes") || rn_name_is(name, "each_byte");
    bool points = rn_name_is(name, "codepoints") || rn_name_is(name, "each_codepoint");
    bool by_line = rn_name_is(name, "lines") || rn_name_is(name, "each_line");
    if (!bytes && !points && !by_line && !rn_name_is(name, "chars") &&
        !rn_name_is(name, "each_char")) return false;
    if (!by_line && argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");

    const String *s = recv.as.str;
    if (!rn_charge(L, s->len)) return false;
    Array *a = NULL;
    if (block.type == RN_NIL) {
        size_t count = by_line ? 0 : bytes ? s->len : rn_u8_count(s->data, s->len);
        a = rn_array(L, count);
        if (!a) return false;
    }
    if (by_line) {
        if (!lines(L, recv, argc, argv, a, block)) return false;
    } else {
        for (size_t i = 0; i < s->len;) {
            uint32_t cp = (unsigned char)s->data[i];
            size_t len = bytes || cp < 128 ? 1 : rn_u8_next(s->data + i, s->len - i, &cp);
            if (points && cp == UINT32_MAX)
                return rn_fail(L, RN_ARGUMENT, "invalid byte sequence in UTF-8");
            Value item = bytes || points ? rn_int(cp) : rn_str(L, s->data + i, len);
            if (!rn_str_emit(L, a, block, item)) return false;
            i += len;
        }
    }
    if (a && name->data[0] == 'e')
        return rn_seq_new(L, rn_obj(RN_ARRAY, a), rn_nil(), EACH, out);
    *out = a ? rn_obj(RN_ARRAY, a) : recv;
    return true;
}
