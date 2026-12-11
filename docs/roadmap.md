# Feuille de route (Roadmap) de Crux

On construit le compilateur par **jalons fonctionnels** : à la fin de chaque version, on a un vrai compilateur qui compile et exécute des programmes `.crx`.

---

## Phase 0 — Fondations
- [x] Cahier des charges & spécification v0.1 (`docs/spec.md`)
- [x] Architecture & feuille de route
- [x] `Makefile`, arborescence, dépôt Git
- [x] Extension VS Code (`editors/vscode/`) avec coloration configurable

## Phase 1 — v0.1 : Le cœur procédural (« Hello World » qui compile !)
- [x] Utilitaires C du compilateur : `Arena`, `StringSlice`, reporting d'erreurs (ligne/colonne)
- [x] **Lexer** complet pour tous les tokens de Crux (y compris les retours à la ligne)
- [x] **Parser** pour : `op`, `var`, `const`, types primitifs, expressions arithmétiques/booléennes, `if`/`else`, `for`, `return`, appels de fonctions, `print`
- [x] **Type Checker v0.1** : vérification des déclarations et du typage strict (pas de conversion implicite) + casts `f64(x)`
- [x] **Codegen C v0.1** + appel silencieux à `gcc`/`clang` (`crux build` et `crux run`)
- [x] Suite de tests end-to-end (`make test`)

## Phase 2 — v0.2 : Mémoire, Strings & Sûreté
- [x] Runtime C : `CrxArena` (bloc `mem { ... }`) et `CrxString` (UTF-8 + interpolation `{expr}`)
- [x] Pointeurs explicites (`*T`, `&x`)
- [x] Null-safety (`?T`, `?*T`, `none`, opérateur `else`)
- [x] Gestion d'erreurs (`!T`, `catch`)
- [x] `enum` et `switch`

## Phase 3 — v0.3 : POO propre & Batteries incluses
- [x] `type` : attributs, visibilité (`+`/`-`), constructeur, méthodes, `self.` obligatoire, convention `to_s()`
- [x] Méthodes/attributs de classe (`static`) + introspection compile-time (`type_name()`, `field_count()`, `fields()`, `methods()`)
- [x] Héritage simple (`type B : A`)
- [x] `mixin` + `use` + mixins standards (`Comparable`, `Equatable`)
- [x] `extend` (sur `type` et sur types primitifs comme `i32`)
- [x] Collections natives : `List<T>`, `Dict<K, V>`, `Set<T>`, `Stack<T>`, `Queue<T>`
- [x] I/O de base (`fs.read`, `fs.write`, `fs.exists`, `input()`)

## Phase 4 — v0.4 : Multi-fichiers & FFI C
- [x] Système de modules (`import`) sans `#include`
- [x] Interopérabilité C (`extern "C" { ... }` + `String.cstr` + flags `-l<lib>`)
- [x] Exemple complet utilisant une lib C externe (`examples/ffi_math.crx` avec `-lm` + lib C custom)

## Phase 5 — v0.5 : Outillage & Expérience développeur (IDE)
- [x] Logo officiel de Crux (SVG/PNG) + icône des fichiers `.crx` dans VS Code
- [x] Snippets d'autocomplétion VS Code (`i8..i64`, `u8..u64`, `f32`/`f64`, blocs `op`/`type`/`for`/`switch`/`mem`)
- [x] Formateur automatique (`crux fmt`) + Format Document dans VS Code
- [x] Serveur LSP intégré (`crux lsp`) : diagnostics temps réel (debounce), autocomplétion, hover riche, Go-to-Definition, Outline, Signature Help + client VS Code (`extension.js`)

## Phase 6 — v0.6 : Confort langage & Bibliothèque standard (`std/`)
- [x] Paramètres par défaut dans les fonctions, méthodes et constructeurs (`op void greet(String name = "monde")`)
- [x] Résolution `import std/<module>` par le compilateur
- [x] `std/math` : `PI`, `E`, `abs`, `min`, `max`, `clamp`, `sqrt`, `pow`, `sin`, `cos`, `floor`, `ceil`
- [x] `std/time` : `now_ms()`, `now_ns()`, `sleep_ms()`, `type Stopwatch`
- [x] `std/random` : générateur `Rng` (xorshift64), `range(min, max)`, `next_f64()`
- [x] Méthodes natives sur `String` intégrées au langage (`is_empty`, `contains`, `starts_with`, `ends_with`, `trim`, `split`, `parse_i32`, `parse_f64`)
- [x] `std/os` : `env()`, `exit()`, `cwd()`, `exec()`

## Phase 7 — v0.7 : Performances, Optimisations & Benchmarks (vitesse & mémoire)
- [x] Mode `--release` sur `crux build` / `crux run` (`-O3 -march=native -flto -DNDEBUG`, suppression des vérifications redondantes)
- [x] Optimisations Codegen C : constantes repliées à la compilation (constant folding), interpolation `String` en un seul buffer (sans allocations intermédiaires), inlining des petites méthodes
- [x] Optimisations mémoire : pools / réutilisation des arènes `mem { ... }`, audit zéro fuite (AddressSanitizer / Valgrind) et empreinte RAM minimale sur `List`/`Dict`/`Set`
- [x] Suite de benchmarks complète **Crux vs C / C++ / Rust / ZC / Go / Java / JS / Python / Lua / Ruby** (vitesse CPU + pic mémoire RSS) sur calculs, strings, structures de données, POO et arènes

## Phase 8 — v0.8 : Diagnostics modernes, Anglais, Génériques, Lambdas & `std/` étendue
- [x] Moteur de diagnostics moderne (`src/diag.c`) : extrait source + `^~~~`, couleurs ANSI, aides `help:`, suggestions Levenshtein (*did you mean*), récupération *panic mode* dans le parser, plafond d'erreurs, warnings (variables inutilisées) + messages & CLI en anglais
- [ ] Passage des commentaires C (`src/`, `runtime/`) et de la documentation en anglais
- [ ] Génériques utilisateur (`type Box<T>`, `op T max<T>(T a, T b)`) par monomorphisation
- [ ] Lambdas & types fonction (fonctions anonymes)
- [ ] Bibliothèque standard étendue : `std/json`, `std/net`, `std/thread`
