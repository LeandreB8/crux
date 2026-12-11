#ifndef CRUX_ARENA_H
#define CRUX_ARENA_H

#include <stddef.h>

// Linked memory chunk internal to the arena (64 KB by default).
typedef struct ArenaChunk {
    struct ArenaChunk *next;
    size_t capacity;
    size_t used;
    unsigned char data[]; // C11 flexible array member (contiguous data)
} ArenaChunk;

// Arena allocator (bump allocator) used to allocate all AST nodes
// in O(1) and free everything at once at the end.
typedef struct {
    ArenaChunk *head;
    size_t default_chunk_size;
} Arena;

// Initializes an empty arena with a default chunk size.
void arena_init(Arena *arena, size_t chunk_size);

// Allocates `size` bytes aligned to 8 bytes and zero-initialized.
void *arena_alloc(Arena *arena, size_t size);

// Frees all memory chunks allocated by the arena in a single call.
void arena_free(Arena *arena);

#endif // CRUX_ARENA_H
