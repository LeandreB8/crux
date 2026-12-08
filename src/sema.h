#ifndef CRUX_SEMA_H
#define CRUX_SEMA_H

#include "arena.h"
#include "ast.h"

#include <stdbool.h>

// Analyse sémantiquement un programme Crux complet :
//  - Vérifie l'existence des variables et fonctions (portées imbriquées)
//  - Applique le typage strict sans conversion implicite (Règle 2)
//  - Vérifie les pointeurs explicites (*T, &x interdit sur const, *ptr = val)
//  - Interdit la modification des `const`
//  - Vérifie les `return`, `break`/`continue` et les interpolations `{var}` dans `print`
//  - Annote chaque Expr avec son `SemaType *resolved_type` (alloué dans `arena`)
// Renvoie true si le programme est valide, false s'il y a au moins une erreur.
bool sema_check_program(const char *filename, Program *program, Arena *arena);

// Écrit le nom lisible d'un SemaType dans `buf` (ex: "*i32", "f64", "List<String>").
void sema_type_format(const SemaType *type, char *buf, size_t buf_size);

#endif // CRUX_SEMA_H
