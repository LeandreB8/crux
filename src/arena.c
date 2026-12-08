#include "arena.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Aligne une taille vers le multiple supérieur de 8 octets (requis pour
// éviter les accès mémoire non alignés sur les structs et pointeurs).
static size_t align_up_8(size_t size) {
    return (size + 7) & ~(size_t)7;
}

// Alloue un nouveau bloc chaîné d'au moins `capacity` octets.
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

// Initialise une arène vide. Si `chunk_size` vaut 0, utilise 64 Ko par défaut.
void arena_init(Arena *arena, size_t chunk_size) {
    arena->head = NULL;
    arena->default_chunk_size = (chunk_size > 0) ? chunk_size : (64 * 1024);
}

// Alloue `size` octets alignés et mis à zéro dans le bloc courant (ou dans
// un nouveau bloc si l'espace restant ne suffit plus).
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

// Parcourt la liste chaînée des blocs de l'arène et les libère tous.
void arena_free(Arena *arena) {
    ArenaChunk *cur = arena->head;
    while (cur != NULL) {
        ArenaChunk *next = cur->next;
        free(cur);
        cur = next;
    }
    arena->head = NULL;
}
