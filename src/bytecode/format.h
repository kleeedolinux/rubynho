#ifndef RN_BYTECODE_FORMAT_H
#define RN_BYTECODE_FORMAT_H
#include "../internal.h"

/* Validate the decoded tree, including lexical references, before publication. */
bool rn_verify_bytecode(rn_State *L, const Function *fn);

#endif
