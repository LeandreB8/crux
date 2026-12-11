#ifndef CRUX_SEMA_H
#define CRUX_SEMA_H

#include "arena.h"
#include "ast.h"

#include <stdbool.h>

// Semantically analyzes a complete Crux program:
//  - Checks variable and function declarations (nested scopes)
//  - Enforces strict typing with no implicit conversions (Rule 2)
//  - Checks explicit pointers (*T, &x forbidden on const, *ptr = val)
//  - Forbids modifying `const` bindings
//  - Checks `return`, `break`/`continue`, and `{var}` interpolations in `print`
//  - Annotates each Expr with its `SemaType *resolved_type` (allocated in `arena`)
// Returns true if the program is valid, false if at least one error occurred.
bool sema_check_program(const char *filename, Program *program, Arena *arena);

// Writes the human-readable name of a SemaType into `buf` (e.g. "*i32", "f64", "List<String>").
void sema_type_format(const SemaType *type, char *buf, size_t buf_size);

#endif // CRUX_SEMA_H
