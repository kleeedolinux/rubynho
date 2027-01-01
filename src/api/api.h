#ifndef RN_API_INTERNAL_H
#define RN_API_INTERNAL_H
#include "internal.h"

static inline bool rn_api_ready(rn_State *L) {
    if (!L || L->status != RN_OK) return false;
    if (L->writing) return rn_fail(L, RN_API, "writer cannot reenter its state");
    return true;
}

bool rn_api_push(rn_State *L, Value value);
const Value *rn_api_at(const rn_State *L, int index);

#endif
