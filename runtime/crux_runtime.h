#ifndef CRUX_RUNTIME_H
#define CRUX_RUNTIME_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>

// Minimal Crux runtime.
// Extended across phases:
//  - Phase 1: basic types and print
//  - Phase 2: CrxArena (mem {} blocks), CrxString (UTF-8)
//  - Phase 3: List<T>, Map<K, V>, Set<T>, I/O

// Representation of a Crux string (UTF-8 with hidden trailing '\0' for C FFI).
typedef struct {
    const char *data;
    uint64_t len;
} CrxString;

#endif // CRUX_RUNTIME_H
