#ifndef RUBYNHO_CLI_SOURCE_H
#define RUBYNHO_CLI_SOURCE_H

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* The extra byte detects oversized input and holds the trailing NUL on success. */
static char *read_source(FILE *stream, size_t limit, size_t *length)
{
    const size_t max = limit == SIZE_MAX ? SIZE_MAX : limit + 1;
    size_t capacity = max < 4096 ? max : 4096;
    size_t used = 0;
    char *data = malloc(capacity);
    *length = 0;
    if (!data) {
        errno = ENOMEM;
        return NULL;
    }

    for (;;) {
        errno = 0;
        used += fread(data + used, 1, capacity - used, stream);
        if (ferror(stream)) {
            int error = errno ? errno : EIO;
            free(data);
            errno = error;
            return NULL;
        }
        if (used < capacity) {
            data[used] = '\0';
            *length = used;
            return data;
        }
        if (capacity == max) {
            free(data);
            errno = EFBIG;
            return NULL;
        }
        capacity = capacity > max / 2 ? max : capacity * 2;
        char *next = realloc(data, capacity);
        if (!next) {
            free(data);
            errno = ENOMEM;
            return NULL;
        }
        data = next;
    }
}

#endif
