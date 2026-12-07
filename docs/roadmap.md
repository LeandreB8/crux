# Feuille de route (Roadmap) de Crux

On construit le compilateur par **jalons fonctionnels** : à la fin de chaque version, on a un vrai compilateur qui compile et exécute des programmes `.crx`.

---

## Phase 0 — Fondations (En cours)
- [x] Cahier des charges & spécification v0.1 (`docs/spec.md`)
- [x] Architecture & feuille de route
- [x] `Makefile`, arborescence, dépôt Git
- [x] Extension VS Code (`editors/vscode/`) avec coloration configurable

## Phase 1 — v0.1 : Le cœur procédural (« Hello World » qui compile !)
- [ ] Utilitaires C du compilateur : `Arena`, `StringSlice`, reporting d'erreurs (ligne/colonne)
- [ ] **Lexer** complet pour tous les tokens de Crux (y compris les retours à la ligne)
- [ ] **Parser** pour : `op`, `var`, `const`, types primitifs, expressions arithmétiques/booléennes, `if`/`else`, `for`, `return`, appels de fonctions, `print`
- [ ] **Type Checker v0.1** : vérification des déclarations et du typage strict (pas de conversion implicite) + casts `f64(x)`
- [ ] **Codegen C v0.1** + appel silencieux à `gcc`/`clang` (`crux build` et `crux run`)
- [ ] Suite de tests end-to-end (`make test`)

## Phase 2 — v0.2 : Mémoire, Strings & Sûreté
- [ ] Runtime C : `CrxArena` (bloc `mem { ... }`) et `CrxString` (UTF-8 + interpolation `{expr}`)
- [ ] Pointeurs explicites (`*T`, `&x`)
- [ ] Null-safety (`?T`, `?*T`, `none`, opérateur `else`)
- [ ] Gestion d'erreurs (`!T`, `catch`)
- [ ] `enum` et `switch`

## Phase 3 — v0.3 : POO propre & Batteries incluses
- [ ] `type` : attributs, visibilité (`+`/`-`), constructeur, méthodes, `self.` obligatoire, convention `to_s()`
- [ ] Héritage simple (`type B : A`)
- [ ] `mixin` + `use`
- [ ] `extend` (sur `type` et sur types primitifs comme `i32`)
- [ ] Collections natives : `List<T>`, `Map<K, V>`, `Set<T>`
- [ ] I/O de base (`fs.read`, `fs.write`, entrée clavier)

## Phase 4 — v0.4 : Multi-fichiers & FFI C
- [ ] Système de modules (`import`) sans `#include`
- [ ] Interopérabilité C (`extern "C" { ... }`)
- [ ] Exemple complet utilisant une lib C externe (ex: SDL ou SQLite)
