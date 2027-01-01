#ifndef RN_OBJECT_H
#define RN_OBJECT_H

#include "internal.h"

bool obj_mixin(rn_State *L, Class *owner, Class *mod);
bool obj_module_method(RN_METHOD_ARGS);
bool obj_const_find_local(rn_State *L, Class *owner, String *name, Value *out);
bool obj_ivar_method(RN_METHOD_ARGS);
bool obj_response(RN_METHOD_ARGS);
bool obj_reflection(RN_METHOD_ARGS);
bool obj_reflects(Value recv, const String *name);
bool obj_method_private(const String *key, Value method);
bool obj_accessor_method(RN_METHOD_ARGS);
bool obj_class_method(RN_METHOD_ARGS);
bool obj_exception_method(RN_METHOD_ARGS);
bool obj_construct(RN_METHOD_ARGS);
bool obj_lookup(rn_State *L, Value recv, String *name, Class **owner, Value *method);
bool obj_invoke(rn_State *L, Value recv, Class *owner, Value method, int argc, const Value *argv, Value block, Value *out);
bool obj_is_a(rn_State *L, Value recv, Class *klass);

#endif
