#ifndef RN_STRING_INTERNAL_H
#define RN_STRING_INTERNAL_H

#include "internal.h"
#include "hash.h"

typedef struct {
    char *data;
    size_t len, cap;
} StrBuf;

bool sb_add(rn_State *L, StrBuf *buf, const char *s, size_t len);
void sb_free(rn_State *L, StrBuf *buf);
bool sb_finish(rn_State *L, StrBuf *buf, Value *out);

/* Scan eight bytes at a time without alignment or aliasing assumptions.
 * Only load a complete word from the caller's bounded span. */
static inline size_t rn_u8_ascii_prefix(const char *data, size_t len) {
    size_t i = 0;
    while (len - i >= sizeof(uint64_t)) {
        uint64_t word;
        memcpy(&word, data + i, sizeof word);
        if (word & UINT64_C(0x8080808080808080)) break;
        i += sizeof word;
    }
    while (i < len && (unsigned char)data[i] < 128) ++i;
    return i;
}

size_t rn_u8_next(const char *data, size_t len, uint32_t *cp);
size_t rn_u8_count(const char *data, size_t len);
size_t rn_str_measure(String *s);
bool rn_str_valid(const String *s);

/* Caller has already normalized the byte index into [0, len]. */
static inline bool rn_str_boundary(const String *s, size_t pos) {
    return !pos || pos == s->len || ((unsigned char)s->data[pos] & 0xc0) != 0x80;
}

bool rn_str_check_boundary(rn_State *L, const String *s, size_t pos);
bool rn_str_as_long(rn_State *L, Value v, int64_t *n);
bool rn_str_as_integer(rn_State *L, Value v, Value *n);
const String *rn_str_as_string(rn_State *L, Value v);

/* The caller still charges for the full byte span. Invalid UTF-8 bytes
 * count individually, so count == len alone never proves ASCII. */
static inline size_t rn_str_length(String *s) {
    if (s->chars == UINT16_MAX) return s->len;
    return s->chars ? s->chars : rn_str_measure(s);
}

static inline bool rn_str_ascii(String *s) {
    if (s->chars) return s->chars == UINT16_MAX;
    if (rn_u8_ascii_prefix(s->data, s->len) != s->len) return false;
    s->chars = UINT16_MAX;
    return true;
}

size_t rn_u8_offset(const char *data, size_t len, size_t index);
size_t rn_u8_encode(uint32_t cp, char out[4]);
const char *rn_str_find(rn_State *L, const char *s, size_t n, const char *sub, size_t m);

String *rn_str_successor(rn_State *L, const String *src);
bool rn_str_mutate(RN_METHOD_ARGS);
bool rn_str_transform(RN_METHOD_ARGS);
bool rn_str_span(rn_State *L, const String *s, int argc, const Value *argv,
                 bool insert, bool deleting, size_t *first, size_t *last);
bool rn_str_slice(RN_METHOD_ARGS);
bool rn_selector_page(rn_State *L, int argc, const Value *argv, uint32_t base, uint64_t *bits);
bool rn_str_strip(RN_METHOD_ARGS);
bool rn_str_case(RN_METHOD_ARGS);
bool rn_str_search(RN_METHOD_ARGS);
bool rn_str_split(RN_METHOD_ARGS);
bool rn_str_emit(rn_State *L, Array *a, Value block, Value item);
bool rn_str_upto(RN_METHOD_ARGS);
bool rn_str_iter(RN_METHOD_ARGS);
bool rn_str_convert(RN_METHOD_ARGS);
bool rn_str_replace(RN_METHOD_ARGS);
bool rn_str_ops(RN_METHOD_ARGS);
/* A weak, unmetered lookup miss is valid until a method edit or GC.
 * Check for a C override separately and retain the operator's stack slot. */
static inline bool rn_builtin_concat(rn_State *L) {
    size_t n = sizeof L->dispatch / sizeof *L->dispatch;
    const DispatchEntry *entry = &L->dispatch[rn_string_hash_byte(RN_STRING_HASH_INIT, '+') % n];
    return L->status == RN_OK && L->top < RN_STACK_MAX &&
           L->depth < L->config.call_limit && !L->keyword_slot &&
           entry->klass == L->classes[RN_STRING] && !entry->owner &&
           rn_name_is(entry->name, "+") &&
           (!L->natives->len || rn_table_get(L->natives, entry->name).type != RN_NATIVE);
}
bool rn_str_append_ascii(rn_State *L, String *s, const char *bytes, size_t count, Value *out);
bool rn_str_concat(rn_State *L, const String *s, Value rhs, Value *out);
bool rn_str_percent(RN_METHOD_ARGS);
size_t rn_str_scan_digits(const char *s, size_t len, int base);
int rn_str_prefix(char c);
double rn_str_float_parse(const char *s, size_t len, bool strict_hex);
String *rn_float_string(rn_State *L, double d);

#endif
