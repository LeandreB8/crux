#ifndef CRUX_RUNTIME_H
#define CRUX_RUNTIME_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>

// Runtime minimal de Crux.
// Sera complété au fil des phases :
//  - Phase 1 : types de base et print
//  - Phase 2 : CrxArena (blocs mem {}), CrxString (UTF-8)
//  - Phase 3 : List<T>, Map<K, V>, Set<T>, I/O

// Représentation d'une chaîne Crux (UTF-8 avec '\0' caché à la fin pour la FFI C).
typedef struct {
    const char *data;
    uint64_t len;
} CrxString;

#endif // CRUX_RUNTIME_H
