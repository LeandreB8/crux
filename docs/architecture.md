# Architecture du compilateur Crux

Le compilateur `crux` est écrit en **C** (C11) et suit un pipeline classique en 5 phases, produisant du code C propre compilé ensuite silencieusement par `gcc` ou `clang`.

```text
fichier.crx
   │
   ▼
[1. Lexer]         src/lexer.c      → Découpe le texte en Tokens
   │
   ▼
[2. Parser]        src/parser.c     → Construit l'Arbre Syntaxique Abstrait (AST)
   │
   ▼
[3. Type Checker]  src/sema.c       → Vérifie les types, la null-safety (?T), les erreurs (!T), la visibilité (+/-)
   │
   ▼
[4. Codegen C]     src/codegen.c    → Génère un fichier .c propre + inclut le runtime Crux
   │
   ▼
[5. Backend C]     gcc / clang      → Compile en binaire natif optimisé
```

---

## Rôle de chaque brique

### 0. Utilitaires internes (`src/arena.c`, `src/common.h`)
Avant même de coder le langage, le compilateur a besoin de ses propres outils en C :
* **Arena Allocator** : toutes les structures de l'AST sont allouées dans une arène et libérées en un seul appel à la fin de la compilation (zéro fuite mémoire, code C ultra-simple).
* **String Slice** (`{ const char* ptr; size_t len; }`) : permet aux tokens de pointer directement dans le buffer du fichier source sans faire de `malloc`/`strdup` à chaque mot.

### 1. Lexer (`src/lexer.c`)
Transforme la chaîne de caractères du fichier `.crx` en une suite linéaire de **Tokens** (`TOKEN_OP`, `TOKEN_VAR`, `TOKEN_IDENT`, `TOKEN_INT_LIT`, `TOKEN_LPAREN`, `TOKEN_NEWLINE`, etc.), chacun contenant sa ligne et sa colonne pour afficher des messages d'erreur précis.

### 2. Parser (`src/parser.c`)
Analyseur syntaxique à **descente récursive** (*Recursive Descent*) + **Pratt Parsing** pour les expressions mathématiques (gère proprement la priorité des opérateurs `*` avant `+`, les appels de fonctions, les accès `a.b`, etc.). Construit l'AST (`src/ast.h`).

### 3. Analyse sémantique (`src/sema.c`)
Parcourt l'AST pour :
* Construire les tables de symboles (portées imbriquées).
* Vérifier que chaque variable/fonction existe.
* Appliquer le typage strict (refuser `i32 + f64`).
* Vérifier la null-safety (`?T` déballé avant usage), les erreurs (`!T`), et la visibilité (`+`/`-`).

### 4. Génération de code C (`src/codegen.c`)
Traduit l'AST validé en code C11 lisible :
* `op i32 add(i32 a, i32 b)` → `int32_t crx_add(int32_t a, int32_t b)`
* `mem { ... }` → création d'une `CrxArena` locale + `crx_arena_free(&arena)` en fin de bloc.
* `String` → `CrxString` (`{ const char* data; uint64_t len; }`).

### 5. Runtime C (`runtime/crux_runtime.h`)
Un petit en-tête C injecté dans le code généré contenant :
* L'implémentation de `CrxArena` (arène mémoire).
* `CrxString` et les fonctions d'affichage (`print`).
* Les collections natives (`List<T>`, `Map<K, V>`, `Set<T>`).
