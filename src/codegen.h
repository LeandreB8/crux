#ifndef CRUX_CODEGEN_H
#define CRUX_CODEGEN_H

#include "ast.h"

#include <stdbool.h>
#include <stdio.h>

// Translates a validated Crux AST (from sema.c) into clean C11 code in `out`.
// Returns true on success.
bool codegen_emit_c(const Program *program, FILE *out);

#endif // CRUX_CODEGEN_H
