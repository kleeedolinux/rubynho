#include "str.h"
#include <stdio.h>

typedef struct {
    rn_State *L;
    StrBuf buf;
    const Obj *path[RN_MAX_DEPTH];
} Format;

static bool append(Format *f, const char *s, size_t n) {
    return sb_add(f->L, &f->buf, s, n);
}

static bool format_text(Format *f, const char *s) {
    return append(f, s, strlen(s));
}

static bool plain_symbol(const String *s, bool label) {
    const unsigned char *p = (const unsigned char *)s->data;
    if (!s->len) return false;
    if (!label && s->len <= 3) {
        static const char *const ops[] = {
            "+", "-", "*", "/", "%", "**", "!", "~", "+@", "-@", "&", "^", "|", "`",
            "<", "<=", ">", ">=", "<<", ">>", "==", "===", "!=", "<=>", "=~", "!~", "[]", "[]="
        };
        for (size_t j = 0; j < sizeof ops / sizeof *ops; ++j)
            if (rn_name_is(s, ops[j])) return true;
    }
    size_t start = 0;
    if (!label && (p[0] == '$' || p[0] == '@'))
        start = p[0] == '@' && s->len > 1 && p[1] == '@' ? 2 : 1;
    if (start == s->len) return false;
    for (size_t i = start; i < s->len; ++i) {
        unsigned char c = p[i];
        if (c >= 128 || c == '_' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) continue;
        if (i > start && c >= '0' && c <= '9') continue;
        return i > start && !start && i == s->len - 1 &&
               (c == '?' || c == '!' || (c == '=' && !label));
    }
    return true;
}

static bool format_quoted(Format *f, const String *s) {
    const char *p = s->data;
    size_t start = 0;
    if (!format_text(f, "\"") || !rn_charge(f->L, s->len)) return false;
    for (size_t i = 0; i < s->len;) {
        uint32_t cp;
        size_t n = rn_u8_next(p + i, s->len - i, &cp);
        char esc[8] = {'\\', 0};
        if (cp == '"' || cp == '\\' ||
            (cp == '#' && i + 1 < s->len && p[i + 1] && strchr("{@$", p[i + 1])))
            esc[1] = (char)cp;
        else if (cp >= 7 && cp <= 13) esc[1] = "abtnvfr"[cp - 7];
        else if (cp == 27) esc[1] = 'e';
        else if (cp == UINT32_MAX)
            snprintf(esc, sizeof esc, "\\x%02X", (unsigned)(unsigned char)p[i]);
        else if (cp < 32 || (cp >= 127 && cp <= 159) || cp == 0x2028 || cp == 0x2029)
            snprintf(esc, sizeof esc, "\\u%04X", (unsigned)cp);
        else { i += n; continue; }
        if (!append(f, p + start, i - start) || !format_text(f, esc)) return false;
        i += n;
        start = i;
    }
    return append(f, p + start, s->len - start) && format_text(f, "\"");
}

static bool format_symbol(Format *f, const String *s, bool label) {
    if (!rn_charge(f->L, s->len)) return false;
    if (!label && !format_text(f, ":")) return false;
    return plain_symbol(s, label) ? append(f, s->data, s->len) : format_quoted(f, s);
}

/* The unsigned subtraction includes INT64_MIN without signed overflow. */
static const char *decimal(char *end, int64_t i) {
    uint64_t n = i < 0 ? UINT64_C(0) - (uint64_t)i : (uint64_t)i;
    do {
        *--end = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    if (i < 0) *--end = '-';
    return end;
}

/* Recursion follows a single bounded path, so aliases print in full while
 * genuine cycles terminate. Only the final result is exposed to the VM. */
static bool render(Format *f, Value v, bool inspect, size_t depth) {
    if (v.type == RN_ARRAY || v.type == RN_HASH || v.type == RN_RANGE_VALUE) {
        if (depth == RN_MAX_DEPTH)
            return rn_fail(f->L, RN_LIMIT, "value nested too deeply to inspect");
        if (!rn_charge(f->L, depth)) return false;
        for (size_t i = 0; i < depth; ++i)
            if (f->path[i] == v.as.obj) return format_text(f, v.type == RN_ARRAY ? "[...]" : "{...}");
        f->path[depth++] = v.as.obj;
    }
    switch (v.type) {
    case RN_NIL: return format_text(f, inspect ? "nil" : "");
    case RN_BOOL: return format_text(f, v.as.boolean ? "true" : "false");
    case RN_INTEGER: {
        char buf[20], *end = buf + sizeof buf;
        const char *p = decimal(end, v.as.i);
        return append(f, p, (size_t)(end - p));
    }
    case RN_BIGINT: case RN_FLOAT: {
        String *s = v.type == RN_FLOAT ? rn_float_string(f->L, v.as.f) : rn_big_string(f->L, v.as.big, 10);
        return s && append(f, s->data, s->len);
    }
    case RN_STRING: case RN_SYMBOL:
        if (!inspect) return append(f, v.as.str->data, v.as.str->len);
        return v.type == RN_SYMBOL ? format_symbol(f, v.as.str, false) : format_quoted(f, v.as.str);
    case RN_ARRAY:
        if (!format_text(f, "[")) return false;
        for (size_t i = 0; i < v.as.array->len; ++i) {
            if (i && !format_text(f, ", ")) return false;
            if (!render(f, v.as.array->items[i], true, depth)) return false;
        }
        return format_text(f, "]");
    case RN_HASH:
        if (!format_text(f, "{")) return false;
        for (size_t i = 0; i < v.as.hash->len; ++i) {
            Entry *e = &v.as.hash->entries[i];
            if (i && !format_text(f, ", ")) return false;
            if (e->key.type == RN_SYMBOL) {
                if (!format_symbol(f, e->key.as.str, true) || !format_text(f, ": ")) return false;
            } else if (!render(f, e->key, true, depth) || !format_text(f, " => ")) return false;
            if (!render(f, e->value, true, depth)) return false;
        }
        return format_text(f, "}");
    case RN_RANGE_VALUE: {
        Range *r = v.as.range;
        return (r->start.type == RN_NIL || render(f, r->start, inspect, depth)) &&
               format_text(f, r->exclusive ? "..." : "..") &&
               (r->end.type == RN_NIL || render(f, r->end, inspect, depth));
    }
    case RN_CLASS: return append(f, v.as.klass->name->data, v.as.klass->name->len);
    case RN_OBJECT: {
        if (v.as.obj == f->L->main.as.obj) return format_text(f, "main");
        String *name = v.as.instance->klass->name;
        return format_text(f, "#<") && append(f, name->data, name->len) && format_text(f, ">");
    }
    case RN_USERDATA: return format_text(f, "#<Userdata>");
    case RN_PROC: return format_text(f, "#<Proc>");
    case RN_NATIVE: case RN_FUNCTION: return format_text(f, "#<Method>");
    default: return rn_fail(f->L, RN_TYPE, "invalid value to inspect");
    }
}

String *rn_format(rn_State *L, Value v, bool inspect) {
    if (!inspect && v.type == RN_STRING) return v.as.str;
    if (v.type == RN_CLASS || (!inspect && v.type == RN_SYMBOL)) {
        const String *s = v.type == RN_CLASS ? v.as.klass->name : v.as.str;
        return rn_charge(L, s->len) ? rn_string(L, s->data, s->len) : NULL;
    }
    if (v.type == RN_NIL) return inspect ? rn_string(L, "nil", 3) : rn_string(L, "", 0);
    if (v.type == RN_BOOL) return v.as.boolean ? rn_string(L, "true", 4) : rn_string(L, "false", 5);
    if (v.type == RN_INTEGER) {
        char buf[20], *end = buf + sizeof buf;
        const char *p = decimal(end, v.as.i);
        return rn_string(L, p, (size_t)(end - p));
    }
    if (v.type == RN_FLOAT) return rn_float_string(L, v.as.f);
    if (v.type == RN_BIGINT) return rn_big_string(L, v.as.big, 10);
    Format f;
    f.L = L;
    f.buf = (StrBuf){0};
    if (!render(&f, v, inspect, 0)) {
        sb_free(L, &f.buf);
        return NULL;
    }
    Value result;
    return sb_finish(L, &f.buf, &result) ? result.as.str : NULL;
}
