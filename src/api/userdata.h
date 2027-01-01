#ifndef RN_API_USERDATA_H
#define RN_API_USERDATA_H

#include "internal.h"

/* The allocation contains a header, optional GC-visible values, alignment
 * padding and opaque host bytes. The collector never scans the payload. */
typedef struct {
    _Alignas(max_align_t) Obj obj;
    const rn_UserType *type;
    uint32_t size;
    uint16_t count;
} Userdata;

_Static_assert(sizeof(Userdata) % _Alignof(max_align_t) == 0,
               "userdata must preserve malloc alignment");

static inline Value *userdata_values(Userdata *u) {
    return (Value *)((unsigned char *)u + sizeof *u);
}
#endif
