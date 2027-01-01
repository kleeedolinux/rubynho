#ifndef RN_COLLECTIONS_H
#define RN_COLLECTIONS_H
#include "internal.h"

bool col_reserve(rn_State *L, Array *a, size_t count);
bool col_eql(Value a, Value b);
bool col_eql_budget(rn_State *L, Value a, Value b, bool *out);
uint64_t col_tagged_hash(rn_Type type, uint64_t hash);
uint64_t col_hash(Value key);
size_t col_find(const Hash *h, Value key);
bool col_get(rn_State *L, Hash *h, Value key, Value *out);
bool col_lookup(rn_State *L, const Hash *h, Value key, size_t *index);
void col_reindex(Hash *h);
bool col_remove(rn_State *L, Hash *h, size_t i);
bool col_as_index(rn_State *L, Value v, int64_t *index);
bool col_dig(rn_State *L, Value recv, int argc, const Value *argv, Value *out);
bool col_mutate(RN_METHOD_ARGS);
bool col_index(RN_METHOD_ARGS);
bool col_transform(RN_METHOD_ARGS);
bool col_sort(RN_METHOD_ARGS);
bool col_filter(RN_METHOD_ARGS);
bool col_operators(RN_METHOD_ARGS);
bool col_hash_access(RN_METHOD_ARGS);
bool col_hash_transform(RN_METHOD_ARGS);
#endif
