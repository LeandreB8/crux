#ifndef CRUX_ARENA_H
#define CRUX_ARENA_H

#include <stddef.h>

// Bloc mémoire chaîné interne à l'arène (64 Ko par défaut).
typedef struct ArenaChunk {
    struct ArenaChunk *next;
    size_t capacity;
    size_t used;
    unsigned char data[]; // Tableau flexible C11 (données contiguës)
} ArenaChunk;

// Allocateur d'arène (Bump Allocator) utilisé pour allouer tous les nœuds
// de l'AST en O(1) et tout libérer d'un seul coup à la fin.
typedef struct {
    ArenaChunk *head;
    size_t default_chunk_size;
} Arena;

// Initialise une arène vide avec une taille de bloc par défaut.
void arena_init(Arena *arena, size_t chunk_size);

// Alloue `size` octets alignés sur 8 octets et initialisés à zéro.
void *arena_alloc(Arena *arena, size_t size);

// Libère tous les blocs mémoire alloués par l'arène en un seul appel.
void arena_free(Arena *arena);

#endif // CRUX_ARENA_H
