#ifndef CRUX_PARSER_H
#define CRUX_PARSER_H

#include "arena.h"
#include "ast.h"
#include "lexer.h"

#include <stdbool.h>
#include <stddef.h>

// État du Parser pendant l'analyse syntaxique d'un fichier .crx.
typedef struct {
    const char *filename;   // Nom du fichier (pour les messages d'erreur)
    Token *tokens;          // Tableau de tous les tokens produits par le Lexer
    size_t count;           // Nombre total de tokens
    size_t pos;             // Index du token courant
    Arena *arena;           // Arène utilisée pour allouer tous les nœuds de l'AST
    bool had_error;         // Vrai si au moins une erreur syntaxique a été rencontrée
} Parser;

// Parse tout un fichier source Crux et renvoie son Program (alloué dans `arena`).
// En cas d'erreur lexicale ou syntaxique, affiche le diagnostic et met `*had_error = true`.
Program *parser_parse_source(const char *filename, const char *source, Arena *arena, bool *had_error);

#endif // CRUX_PARSER_H
