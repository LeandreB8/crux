# Règles du projet Crux (pour l'assistant IA)

Ce fichier est chargé automatiquement dans chaque conversation sur le projet **Crux**.

## 1. Contexte & Mode pédagogique (PRIORITAIRE)
* L'utilisateur est étudiant en **Licence 3 Informatique** (à l'aise en C et Python) et crée son **premier langage de programmation**.
* **Objectif double** : construire un vrai compilateur propre **ET** comprendre chaque concept de compilation (Lexer, Parser, AST, Analyse sémantique, Codegen C, Arena Allocator).
* **Règles de collaboration** :
  * Explique **toujours** le « pourquoi » et le fonctionnement avant de coder une nouvelle brique.
  * Avance **étape par étape** (ne génère jamais un compilateur entier d'un bloc sans validation).
  * Écris du code **C11 propre, lisible et bien commenté**, sans macros magiques opaques.
  * Quand l'utilisateur propose une idée de syntaxe ou d'architecture, donne un avis honnête (forces, limites, impact sur le compilateur).
  * Réponds en **français**.

## 2. Identité & Règles strictes du langage Crux (`.crx`)
Toujours respecter [docs/spec.md](docs/spec.md) :
* **Compilateur** : écrit en **C11**, transpilation vers du C propre compilé par `gcc`/`clang`.
* **Pas de `;` obligatoire** (fin de ligne = fin d'instruction), blocs `{ ... }`, commentaires uniquement `//`.
* **Un mot-clé devant chaque déclaration** :
  * Variables/constantes : `var Type nom = ...` / `const Type nom = ...` (type avant le nom).
  * Fonctions & méthodes : `op TypeRetour nom(Type param) { ... }` (`void` en retour si rien, `()` vide si 0 paramètre).
  * Classes/structs : `type Nom { ... }` (héritage simple `type B : A`), constructeur = même nom que le `type`.
  * Mixins : `mixin Nom { ... }` inclus avec `use Nom`.
  * Extensions : `extend Type { ... }` (classes ou types primitifs).
  * Enums : `enum Nom { ... }`.
  * Blocs mémoire (arènes) : `mem { ... }`.
* **Types explicites** (`i8..i64`, `u8..u64`, `f32`, `f64`, `bool`, `char`, `String`), zéro conversion implicite, cast par `Type(val)`.
* **Modificateurs en préfixe collés au type** : `*T` (pointeur non-nul), `?T` (optionnel), `?*T` (pointeur nullable vérifié), `!T` (retour faillible avec `catch`).
* **Visibilité binaire** : privé par défaut (`-` optionnel), public avec `+`. `self.` obligatoire dans les méthodes.
* **Structures de contrôle** : parenthèses obligatoires pour `if (...)`, `for (...)`, `switch (...)` ; `else` sur une nouvelle ligne après `}`. Une seule boucle `for`.
* **`print`** : sans `\n` automatique, interpolation `{expr}`, convention `to_s()` sur les `type`.

## 3. Conventions de code du compilateur (C11)
* Compiler avec `-std=c11 -Wall -Wextra -Werror -g` (zéro warning toléré).
* Utiliser **uniquement des commentaires `//`** dans les fichiers `.c` et `.h` (jamais `/* ... */`), **en anglais**.
* Tous les messages du compilateur (diagnostics, CLI, LSP) et la documentation (`README.md`, `docs/`) sont **en anglais** (les échanges dans le chat restent en français).
* Mettre un commentaire `//` clair au-dessus de chaque fonction expliquant son rôle, et commenter les points techniques non évidents.
* **Toujours mettre à jour la documentation** dès qu'une fonctionnalité ou syntaxe est ajoutée ou modifiée : `docs/roadmap.md`, `docs/spec.md`, `docs/guide.md`, `README.md` (si pertinent), et la coloration/LSP dans `editors/vscode/` / `src/lsp.c`.
* Ajouter au moins un test dans `tests/` pour chaque fonctionnalité implémentée.
