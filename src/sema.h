#ifndef CRUX_SEMA_H
#define CRUX_SEMA_H

#include "ast.h"

#include <stdbool.h>

// Analyse sémantiquement un programme Crux complet :
//  - Vérifie l'existence des variables et fonctions (portées imbriquées)
//  - Applique le typage strict sans conversion implicite (Règle 2)
//  - Interdit la modification des `const`
//  - Vérifie les `return`, `break`/`continue` et les interpolations `{var}` dans `print`
//  - Annote chaque Expr avec son `resolved_type` pour le générateur de C
// Renvoie true si le programme est valide, false s'il y a au moins une erreur.
bool sema_check_program(const char *filename, Program *program);

// Renvoie le nom lisible d'un ResolvedType (pour les messages d'erreur et le debug).
const char *resolved_type_name(ResolvedType type);

#endif // CRUX_SEMA_H
