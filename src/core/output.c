#include "core.h"

typedef enum { PRINT, PUTS, INSPECT } OutputMode;

static bool emit(rn_State *L, Value value, OutputMode mode)
{
    if (mode != INSPECT && value.type == RN_NIL)
        return mode == PRINT || rn_write(L, "\n", 1);

    String *s = NULL;
    if (value.type == RN_OBJECT) {
        String *name = mode == INSPECT ? rn_string(L, "inspect", 7) : rn_string(L, "to_s", 4);
        if (!name || !rn_push(L, value) || !rn_push(L, rn_obj(RN_STRING, name))) return false;
        Value converted;
        if (!rn_send(L, value, name, 0, NULL, rn_nil(), &converted)) return false;
        L->top -= 2;
        if (converted.type == RN_STRING) s = converted.as.str;
    }
    if (!s) s = value.type == RN_STRING && mode != INSPECT
              ? value.as.str : rn_format(L, value, mode == INSPECT);
    if (!s) return false;

    bool newline = mode == INSPECT ||
        (mode == PUTS && (!s->len || s->data[s->len - 1] != '\n'));
    if (s->len && !rn_write(L, s->data, s->len)) return false;
    return !newline || rn_write(L, "\n", 1);
}

/* Traverse the current path only. A shared subarray prints again when
 * reached through another parent, while a cycle prints a placeholder. */
static bool puts_array(rn_State *L, Array *root)
{
    struct Cursor { Array *array; size_t index; } path[RN_MAX_DEPTH];
    size_t depth = 1;
    if (!rn_push(L, rn_obj(RN_ARRAY, root))) return false;
    path[0] = (struct Cursor){root, 0};
    while (depth) {
        struct Cursor *current = &path[depth - 1];
        if (!current->array) return rn_fail(L, RN_TYPE, "invalid array in puts");
        if (current->index >= current->array->len) {
            --L->top;
            depth--;
            continue;
        }
        if (!rn_charge(L, 1)) return false;
        Value item = current->array->items[current->index++];
        if (item.type != RN_ARRAY) {
            if (!emit(L, item, PUTS)) return false;
            continue;
        }
        if (!rn_charge(L, depth)) return false;
        size_t i = 0;
        while (i < depth && path[i].array != item.as.array) i++;
        if (i < depth) {
            if (!rn_write(L, "[...]\n", 6)) return false;
        } else {
            if (depth == RN_MAX_DEPTH)
                return rn_fail(L, RN_LIMIT, "array nested too deeply for puts");
            if (!rn_push(L, item)) return false;
            path[depth++] = (struct Cursor){item.as.array, 0};
        }
    }
    return true;
}

bool rn_core_output(RN_METHOD_ARGS)
{
    (void)recv;
    (void)block;
    OutputMode mode;
    if (rn_name_is(name, "puts") || rn_name_is(name, "warn")) mode = PUTS;
    else if (rn_name_is(name, "print")) mode = PRINT;
    else if (rn_name_is(name, "p")) mode = INSPECT;
    else return false;

    *out = rn_nil();
    if (!argc) return !rn_name_is(name, "puts") || rn_write(L, "\n", 1);
    if (!rn_charge(L, (uint64_t)argc)) return false;

    /* User to_s methods may trigger GC and even mutate their parent array. */
    bool ok = true;
    size_t top = L->top;
    for (int i = 0; i < argc && ok; i++) {
        ok = mode == PUTS && argv[i].type == RN_ARRAY
            ? puts_array(L, argv[i].as.array) : emit(L, argv[i], mode);
    }
    L->top = top;
    if (!ok) return false;
    if (mode == INSPECT) {
        if (argc == 1) {
            *out = argv[0];
        } else {
            Array *values = rn_array(L, (size_t)argc);
            if (!values) return false;
            for (int i = 0; i < argc; i++)
                if (!rn_array_push(L, values, argv[i])) return false;
            *out = rn_obj(RN_ARRAY, values);
        }
    }
    return true;
}
