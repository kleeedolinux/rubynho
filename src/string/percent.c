#include "str.h"
#include <math.h>
#include <stdio.h>

typedef struct {
    size_t width, precision;
    bool left, zero, alt;
    char sign, type;
} Spec;

/* Decimal fields are bounded before they reach either padding or libc. */
static bool percent_number(rn_State *L, const String *s, size_t *pos, size_t *out) {
    size_t n = 0;
    while (*pos < s->len && s->data[*pos] >= '0' && s->data[*pos] <= '9') {
        n = n * 10 + (size_t)(s->data[(*pos)++] - '0');
        if (n > 65536) return rn_fail(L, RN_LIMIT, "format field too large");
    }
    *out = n;
    return true;
}

static bool padding(rn_State *L, StrBuf *b, char c, size_t len) {
    if (!len) return true;
    char pad[64];
    memset(pad, c, sizeof pad);
    while (len) {
        size_t n = len < sizeof pad ? len : sizeof pad;
        if (!sb_add(L, b, pad, n)) return false;
        len -= n;
    }
    return true;
}

static bool text_field(rn_State *L, StrBuf *b, Spec f, Value v) {
    const char *data;
    size_t len, chars;
    char encoded[4];
    if (f.type == 'c') {
        if (v.type == RN_STRING && v.as.str->len) {
            data = v.as.str->data;
            len = rn_u8_next(data, v.as.str->len, NULL);
        } else {
            if (v.type == RN_FLOAT && v.as.f >= 0 && v.as.f < 0x110000) v = rn_int((int64_t)v.as.f);
            if (v.type != RN_INTEGER || v.as.i < 0 || v.as.i > 0x10ffff ||
                !(len = rn_u8_encode((uint32_t)v.as.i, encoded)))
                return rn_fail(L, RN_ARGUMENT, "invalid character");
            data = encoded;
        }
        chars = 1;
    } else {
        String *s = rn_format(L, v, f.type == 'p');
        if (!s || !rn_charge(L, s->len)) return false;
        data = s->data;
        len = f.precision < s->len ? rn_u8_offset(data, s->len, f.precision) : s->len;
        chars = f.width ? rn_u8_count(data, len) : 0;
    }
    size_t pad = f.width > chars ? f.width - chars : 0;
    return (f.left || padding(L, b, ' ', pad)) && sb_add(L, b, data, len)
        && (!f.left || padding(L, b, ' ', pad));
}

static bool numeric_field(rn_State *L, StrBuf *b, Spec f, Value v) {
    if (!rn_isnum(v)) return rn_fail(L, RN_TYPE, "expected number for format");
    char buf[480], prefix[4], fill = '0', c = f.type;
    const char *data = buf;
    size_t n, pre = 0, zeros = 0, fraction = 0;
    if (strchr("feEgG", c)) {
        if (f.precision == SIZE_MAX) f.precision = 6;
        if (f.precision > 128) return rn_fail(L, RN_LIMIT, "float precision too large");
        if (!rn_charge(L, f.precision + 1)) return false;
        /* Ruby prints the exact integer with trailing zeros for %f. */
        if (c == 'f' && v.type != RN_FLOAT) {
            fraction = f.precision;
            f.precision = SIZE_MAX;
            c = 'd';
        }
    }
    if (strchr("feEgG", c)) {
        double x = v.type == RN_FLOAT ? v.as.f : v.type == RN_INTEGER ?
                   (double)v.as.i : rn_big_double(v.as.big);
        if (signbit(x) && !isnan(x)) f.sign = '-';
        if (f.sign) prefix[pre++] = f.sign;
        if (!isfinite(x)) {
            data = isnan(x) ? "NaN" : "Inf";
            n = 3;
            f.zero = false;
        } else {
            int p = (int)f.precision, written;
            x = fabs(x);
            /* Use only literal format strings, never the input format. */
            if (c == 'f') written = snprintf(buf, sizeof buf, f.alt ? "%#.*f" : "%.*f", p, x);
            else if (c == 'e' || c == 'E')
                written = snprintf(buf, sizeof buf, f.alt ? "%#.*e" : "%.*e", p, x);
            else written = snprintf(buf, sizeof buf, f.alt ? "%#.*g" : "%.*g", p, x);
            if (written < 0 || (size_t)written >= sizeof buf)
                return rn_fail(L, RN_RANGE, "float format too large");
            n = (size_t)written;
            /* Ignore the host's locale-specific decimal separator. */
            size_t point = 0;
            while (point < n && buf[point] >= '0' && buf[point] <= '9') ++point;
            if (point < n && buf[point] != 'e' && buf[point] != '.') {
                size_t end = point + 1;
                while (end < n && buf[end] != 'e' && !(buf[end] >= '0' && buf[end] <= '9')) ++end;
                buf[point] = '.';
                memmove(buf + point + 1, buf + end, n - end);
                n -= end - point - 1;
            }
            if (c == 'E' || c == 'G')
                for (size_t j = 0; j < n; j++) if (buf[j] == 'e') buf[j] = 'E';
        }
    } else {
        unsigned radix = c == 'b' || c == 'B' ? 2 : c == 'o' ? 8 :
                         c == 'x' || c == 'X' ? 16 : 10;
        bool negative, complement = false;
        if (v.type == RN_FLOAT) {
            if (!(v.as.f >= -0x1p63 && v.as.f < 0x1p63))
                return rn_fail(L, RN_RANGE, "integer format out of range");
            v = rn_int((int64_t)v.as.f);
        }
        if (v.type == RN_BIGINT) {
            if (radix != 10) return rn_fail(L, RN_RANGE, "expected machine integer for radix");
            String *s = rn_big_string(L, v.as.big, 10);
            if (!s) return false;
            negative = s->len && s->data[0] == '-';
            data = s->data + negative;
            n = s->len - negative;
        } else {
            negative = v.as.i < 0;
            complement = negative && radix != 10 && !f.sign;
            uint64_t x = (uint64_t)v.as.i;
            const char *digits = c == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            size_t pos = sizeof buf;
            if (complement) {
                /* Ruby uses .. followed by a sign digit and the significant bits. */
                x = ~x;
                fill = digits[radix - 1];
                while (x) {
                    buf[--pos] = digits[radix - 1 - x % radix];
                    x /= radix;
                }
                buf[--pos] = fill;
            } else {
                if (negative) x = 0 - x;
                if (!x && f.precision) buf[--pos] = '0';
                while (x) {
                    buf[--pos] = digits[x % radix];
                    x /= radix;
                }
            }
            data = buf + pos;
            n = sizeof buf - pos;
        }
        if (negative && !complement) f.sign = '-';
        if (f.sign) prefix[pre++] = f.sign;
        if (f.alt && (radix == 16 || radix == 2) && n && data[0] != '0') {
            prefix[pre++] = '0';
            prefix[pre++] = c;
        }
        if (complement) { prefix[pre++] = '.'; prefix[pre++] = '.'; }
        if (f.precision != SIZE_MAX) {
            f.zero = false;
            size_t length = n + (complement ? 2u : 0u);
            if (f.precision > length) zeros = f.precision - length;
        }
        if (f.alt && radix == 8 && !complement && !zeros && (!n || data[0] != '0')) zeros = 1;
    }
    size_t width = n + pre + zeros + (fraction ? fraction + 1 : 0);
    size_t pad = f.width > width ? f.width - width : 0;
    if (f.zero && !f.left) { zeros += pad; pad = 0; }
    return (f.left || padding(L, b, ' ', pad)) && sb_add(L, b, prefix, pre)
        && padding(L, b, fill, zeros) && sb_add(L, b, data, n)
        && (!fraction || (sb_add(L, b, ".", 1) && padding(L, b, '0', fraction)))
        && (!f.left || padding(L, b, ' ', pad));
}

bool rn_str_percent(RN_METHOD_ARGS) {
    (void)block;
    if (recv.type != RN_STRING || !rn_name_is(name, "%")) return false;
    if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one format argument");
    const String *s = recv.as.str;
    if (!rn_charge(L, s->len)) return false;
    const Array *args = argv[0].type == RN_ARRAY ? argv[0].as.array : NULL;
    size_t used = 0;
    StrBuf b = {0};
    for (size_t i = 0; i < s->len;) {
        size_t start = i;
        while (i < s->len && s->data[i] != '%') ++i;
        if (i != start && !sb_add(L, &b, s->data + start, i - start)) goto fail;
        if (i == s->len) break;
        ++i;
        if (i < s->len && s->data[i] == '%') {
            ++i;
            if (!sb_add(L, &b, "%", 1)) goto fail;
            continue;
        }
        Spec f = {.precision = SIZE_MAX};
        while (i < s->len) {
            char flag = s->data[i];
            if (flag == '-') f.left = true;
            else if (flag == '0') f.zero = true;
            else if (flag == '#') f.alt = true;
            else if (flag == '+' || flag == ' ') { if (f.sign != '+') f.sign = flag; }
            else break;
            ++i;
        }
        if (!percent_number(L, s, &i, &f.width)) goto fail;
        if (i < s->len && s->data[i] == '.') {
            ++i;
            if (!percent_number(L, s, &i, &f.precision)) goto fail;
        }
        if (i == s->len || !s->data[i] || !strchr("spcdiuoxXbBfeEgG", s->data[i])) {
            rn_fail(L, RN_ARGUMENT, "invalid or unsupported format");
            goto fail;
        }
        f.type = s->data[i++];
        if (used >= (args ? args->len : 1)) {
            rn_fail(L, RN_ARGUMENT, "too few arguments for format");
            goto fail;
        }
        Value v = args ? args->items[used] : argv[0];
        ++used;
        if (strchr("spc", f.type)) {
            if (!text_field(L, &b, f, v)) goto fail;
        } else if (!numeric_field(L, &b, f, v)) goto fail;
    }
    return sb_finish(L, &b, out);
fail:
    sb_free(L, &b);
    return false;
}
