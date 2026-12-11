#ifndef CRUX_MONO_H
#define CRUX_MONO_H

#include "arena.h"
#include "ast.h"

#include <stdbool.h>

// Monomorphizes all user-defined generic types (`type Box<T>`) and generic
// functions (`op T identity<T>(T x)`) in `program` into concrete AST nodes.
// Returns true on success, or false if an instantiation error occurred.
bool mono_program(const char *filename, Program *program, Arena *arena);

#endif // CRUX_MONO_H
