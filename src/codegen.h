#ifndef CRUX_CODEGEN_H
#define CRUX_CODEGEN_H

#include "ast.h"

#include <stdbool.h>
#include <stdio.h>

// Traduit un AST Crux validé (par sema.c) en code C11 propre dans le flux `out`.
// Renvoie true en cas de succès.
bool codegen_emit_c(const Program *program, FILE *out);

#endif // CRUX_CODEGEN_H
