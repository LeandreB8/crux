#include "arena.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Aligns a size up to the next multiple of 8 bytes (required to
// avoid unaligned memory accesses on structs and pointers).
static size_t align_up_8(size_t size) {
    return (size + 7) & ~(size_t)7;
}

// Allocates a new linked chunk of at least `capacity` bytes.
static ArenaChunk *arena_new_chunk(size_t capacity) {
    ArenaChunk *chunk = (ArenaChunk *)malloc(sizeof(ArenaChunk) + capacity);
    if (chunk == NULL) {
        fprintf(stderr, "Erreur fatale: mémoire insuffisante dans l'arène (%zu octets).\n", capacity);
        exit(1);
    }
    chunk->next = NULL;
    chunk->capacity = capacity;
    chunk->used = 0;
    return chunk;
}

// Initializes an empty arena. If `chunk_size` is 0, defaults to 64 KB.
void arena_init(Arena *arena, size_t chunk_size) {
    arena->head = NULL;
    arena->default_chunk_size = (chunk_size > 0) ? chunk_size : (64 * 1024);
}

// Allocates `size` aligned, zeroed bytes in the current chunk (or in
// a new chunk if the remaining space is insufficient).
void *arena_alloc(Arena *arena, size_t size) {
    size_t aligned = align_up_8(size);
    if (aligned == 0) {
        aligned = 8;
    }

    if (arena->head == NULL || arena->head->used + aligned > arena->head->capacity) {
        size_t cap = arena->default_chunk_size;
        if (aligned > cap) {
            cap = aligned;
        }
        ArenaChunk *chunk = arena_new_chunk(cap);
        chunk->next = arena->head;
        arena->head = chunk;
    }

    void *ptr = arena->head->data + arena->head->used;
    arena->head->used += aligned;
    memset(ptr, 0, aligned);
    return ptr;
}

// Walks the linked list of arena chunks and frees them all.
void arena_free(Arena *arena) {
    ArenaChunk *cur = arena->head;
    while (cur != NULL) {
        ArenaChunk *next = cur->next;
        free(cur);
        cur = next;
    }
    arena->head = NULL;
}
