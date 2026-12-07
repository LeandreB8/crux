# Projet : Nouveau Langage de Programmation

## 1. Vision & Philosophie

* **Objectif :** Créer un langage compilé aussi rapide que le C, mais lisible, moderne et facile à apprendre.

* **Minimalisme strict :** Aller à l'essentiel, sans exceptions ni multiples façons de faire la même chose.

* **Batteries incluses :** Zéro `#include` pour les outils du quotidien. Tout ce dont un développeur a besoin pour démarrer un projet complet est disponible nativement.

## 2. Architecture & Performance

* **Modèle de compilation :** Transpilation vers du **C** propre, compilé ensuite silencieusement par `gcc` ou `clang` (bénéficie de 30 ans d'optimisations et de la portabilité matérielle).

* **Gestion de la mémoire :**

  * **Pile (Stack) par défaut** pour les types simples et petites structures.

  * **Arena Allocator automatique** géré par le langage (zéro `malloc`/`free` côté utilisateur, libération instantanée par portée ou par bloc).

* **Pointeurs & Références :** Pointeurs explicites autorisés sans restriction d'aliasing complexe (pas de *borrow checker* bloquant). Passage par valeur pour les types simples, passage explicite par pointeur/référence pour modifier ou éviter de grosses copies.

## 3. Les 6 Règles Strictes

1. **Une seule façon de faire chaque chose :**

   * Une seule boucle (`for` qui gère aussi le `while` et l'itération).

   * Déclaration simple et explicite (ex: `let` / `const`).

2. **Typage strict sans conversion implicite :** Pas de mélange silencieux entre types (ex: impossible d'additionner `int` et `float` sans conversion explicite).

3. **Null-Safety :** Pas de `null` par défaut. Les valeurs potentiellement absentes doivent utiliser un type optionnel explicite (ex: `Type?`) et être vérifiées avant usage.

4. **Visibilité binaire :** Uniquement privé (par défaut) ou public (`pub`).

5. **POO propre et sans ambiguïté :**

   * Attributs et méthodes sur les classes/structs (et méthodes attachables aux types primitifs sans coût mémoire).

   * **Héritage simple** uniquement (1 seul parent max).

   * **Mixins** (inspirés de Ruby) pour partager du code entre classes différentes.

6. **Zéro `#include` :** Structure modulaire par fichier, fonctions de base toujours accessibles.

## 4. Fonctionnalités Natives ("Batteries Incluses")

* **Structures de données intégrées :** `String` (sécurisée), `List<T>` (tableau dynamique), `Map<K, V>` (dictionnaire), `Set<T>`.

* **Entrées / Sorties (I/O) :** Lecture/écriture de fichiers, entrées clavier, affichage terminal.

* **Interopérabilité C (FFI) :** Capacité d'appeler facilement des bibliothèques C externes (ex: SDL, OpenGL, SQLite, réseau) en quelques lignes.