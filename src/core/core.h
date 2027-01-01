#ifndef RN_CORE_H
#define RN_CORE_H

#include "../internal.h"

bool rn_core_output(RN_METHOD_ARGS);
bool rn_core_proc(RN_METHOD_ARGS);
bool rn_core_steps(rn_State *L, Value block, Value first, Value end, Value by, bool exclusive);
bool rn_core_step_enum(rn_State *L, Value first, Value end, Value by, bool exclusive, Value *out);
bool rn_core_iterations(RN_METHOD_ARGS);
bool rn_core_range(RN_METHOD_ARGS);
bool rn_core_math(RN_METHOD_ARGS);
bool rn_core_exception(RN_METHOD_ARGS);
bool rn_core_numconv(RN_METHOD_ARGS);
bool rn_core_objectconv(RN_METHOD_ARGS);
bool rn_core_enumerable(RN_METHOD_ARGS);

#endif
