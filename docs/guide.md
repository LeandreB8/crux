# Guide complet du langage Crux

Bienvenue dans la documentation officielle de **Crux** (`.crx`). Ce guide couvre l'ensemble du langage, de ses bases syntaxiques jusqu'à la gestion mémoire par arènes, la bibliothèque standard et l'interopérabilité C.

---

## Table des matières

1. [Premiers pas & CLI](#1-premiers-pas--cli)
2. [Syntaxe fondamentale](#2-syntaxe-fondamentale)
3. [Types, variables et constantes](#3-types-variables-et-constantes)
4. [Chaînes de caractères (`String`) & `print`](#4-chaînes-de-caractères-string--print)
5. [Opérateurs et structures de contrôle](#5-opérateurs-et-structures-de-contrôle)
6. [Fonctions (`op`) et paramètres par défaut](#6-fonctions-op-et-paramètres-par-défaut)
7. [Pointeurs, Null-Safety et gestion d'erreurs](#7-pointeurs-null-safety-et-gestion-derreurs)
8. [Programmation orientée objet (`type`, `mixin`, `enum`, `extend`)](#8-programmation-orientée-objet-type-mixin-enum-extend)
9. [Collections natives](#9-collections-natives)
10. [Entrées / Sorties (`fs` et `input`)](#10-entrées--sorties-fs-et-input)
11. [Mémoire et arènes (`mem`)](#11-mémoire-et-arènes-mem)
12. [Modules (`import`) et bibliothèque standard (`std/`)](#12-modules-import-et-bibliothèque-standard-std)
13. [Interopérabilité C (`extern "C"`)](#13-interopérabilité-c-extern-c)
14. [Outillage : formateur, LSP et mode `--release`](#14-outillage--formateur-lsp-et-mode---release)

---

## 1. Premiers pas & CLI

Un programme minimal (`hello.crx`) :

```crux
op i32 main(List<String> args) {
    print("Bonjour depuis Crux !\n")
    return 0
}
```

Exécution et compilation :

```bash
crux run hello.crx                 # Compile et exécute
crux build hello.crx               # Génère le binaire ./hello
crux build --release hello.crx     # Compile avec -O3 -march=native -flto -DNDEBUG
crux check hello.crx               # Vérifie syntaxe et types sans produire de binaire
crux fmt hello.crx                 # Formate le fichier source en place
crux emit-c hello.crx              # Affiche le code C11 généré
```

---

## 2. Syntaxe fondamentale

Crux applique la règle **« une seule façon de faire chaque chose »** :

* **Extension** : `.crx` (encodage UTF-8).
* **Fin d'instruction** : le retour à la ligne termine l'instruction (pas de `;` obligatoire).
* **Blocs** : délimités par `{ ... }`.
* **Commentaires** : uniquement sur une ligne avec `//` (pas de `/* ... */`).
* **Un mot-clé devant chaque déclaration** : `var`, `const`, `op`, `type`, `mixin`, `enum`, `extend`, `import`, `extern`.
* **Mots-clés réservés** :
  `var`, `const`, `op`, `type`, `mixin`, `enum`, `extend`, `use`, `import`, `extern`, `mem`, `static`, `if`, `else`, `for`, `in`, `switch`, `case`, `default`, `break`, `continue`, `return`, `catch`, `self`, `none`, `true`, `false`, `void`.

---

## 3. Types, variables et constantes

### Déclarations

Le **type précède toujours le nom** :

```crux
var i32 compteur = 0          // Variable modifiable
const f64 PI = 3.14159        // Constante immuable
var bool actif = true
var char lettre = 'A'
```

### Types primitifs

Tous les types numériques ont une taille explicite :

| Catégorie | Types |
| :--- | :--- |
| Entiers signés | `i8`, `i16`, `i32`, `i64` |
| Entiers non signés | `u8`, `u16`, `u32`, `u64` |
| Flottants | `f32`, `f64` |
| Autres | `bool`, `char`, `void` (retour d'`op` uniquement) |

### Typage strict & conversions explicites

Il n'existe **aucune conversion implicite** entre types numériques (ex. `i32 + f64` est refusé à la compilation). Les conversions s'écrivent avec le nom du type cible :

```crux
var i32 a = 5
var f64 b = f64(a) + 2.5
var i32 tronque = i32(b)      // 7
```

---

## 4. Chaînes de caractères (`String`) & `print`

### Représentation et interpolation

`String` est une chaîne UTF-8 native stockant sa longueur en octets (accès `.len` en O(1)) avec un octet nul `\0` caché pour la compatibilité C directe via `.cstr`.

Toute expression placée entre `{...}` dans un littéral `String` est interpolée et vérifiée à la compilation :

```crux
var String nom = "Crux"
var i32 version = 7
var String msg = "Langage {nom} v0.{version}"
```

`print(...)` affiche sans ajouter de retour à la ligne automatique (utilisez `\n` explicitement) :

```crux
print("{msg}\n")
```

### Propriétés et méthodes natives de `String`

Disponibles partout, sans `import` :

| Membre | Retour | Description |
| :--- | :--- | :--- |
| `s.len` | `u64` | Longueur en octets (O(1)) |
| `s.cstr` | `*u8` | Pointeur C terminé par `\0` (sans copie) |
| `s.is_empty()` | `bool` | Vrai si `s.len == 0` |
| `s.contains(sub)` | `bool` | Vrai si `sub` apparaît dans `s` |
| `s.starts_with(pre)` | `bool` | Vrai si `s` commence par `pre` |
| `s.ends_with(suf)` | `bool` | Vrai si `s` se termine par `suf` |
| `s.trim()` | `String` | Supprime les espaces/retours en début et fin |
| `s.split(sep)` | `List<String>` | Découpe la chaîne selon le séparateur `sep` |
| `s.parse_i32()` | `!i32` | Convertit en `i32` (faillible, à gérer avec `catch`) |
| `s.parse_f64()` | `!f64` | Convertit en `f64` (faillible, à gérer avec `catch`) |

Exemple :

```crux
var String ligne = "  10, 20, 30  "
var List<String> parts = ligne.trim().split(",")
var i32 somme = 0

for (String p in parts) {
    var i32 n = p.trim().parse_i32() catch err {
        print("Erreur de parsing : {err}\n")
        return 1
    }
    somme += n
}
print("Somme = {somme}\n")
```

---

## 5. Opérateurs et structures de contrôle

### Opérateurs

* Arithmétiques : `+`, `-`, `*`, `/`, `%`
* Affectation composée : `=`, `+=`, `-=`, `*=`, `/=`
* Comparaison : `==`, `!=`, `<`, `<=`, `>`, `>=`
* Logiques : `&&`, `||`, `!`
* Adresse / déréférencement : `&x`, `*ptr`

### Conditions : `if` / `else`

Les parenthèses autour de la condition sont obligatoires. `else` se place **sur une nouvelle ligne** après `}` :

```crux
if (score >= 100) {
    print("Victoire !\n")
}
else if (score >= 50) {
    print("Bien joué\n")
}
else {
    print("Essaie encore\n")
}
```

### Branchement multiple : `switch`

Chaque `case` possède son propre bloc `{ ... }` (pas de fallthrough implicite) :

```crux
switch (code) {
    case 200 { print("OK\n") }
    case 404 { print("Introuvable\n") }
    default { print("Code {code}\n") }
}
```

### La boucle unique : `for`

Crux n'a qu'un seul mot-clé de boucle (`for`), décliné en quatre formes :

```crux
// 1. Plage entière (0 inclus à 10 exclu)
for (i32 i in 0..10) {
    print("{i} ")
}

// 2. Parcours d'une collection (List, etc.)
for (String arg in args) {
    print("{arg}\n")
}

// 3. Condition (équivalent while)
var i32 n = 5
for (n > 0) {
    n -= 1
}

// 4. Boucle infinie
for () {
    break
}
```

`break` (sortir de la boucle) et `continue` (passer à l'itération suivante) fonctionnent dans toutes les formes de `for`.

---

## 6. Fonctions (`op`) et paramètres par défaut

Toute fonction commence par `op`, suivi du type de retour (`void` si aucun), du nom et des paramètres :

```crux
op i32 add(i32 a, i32 b) {
    return a + b
}

op void greet(String nom = "monde", i32 fois = 1) {
    for (i32 i in 0..fois) {
        print("Salut {nom} !\n")
    }
}
```

Les paramètres ayant une valeur par défaut doivent être placés **en fin de liste**. Cela fonctionne sur les fonctions, méthodes, extensions et constructeurs.

### Point d'entrée `main`

```crux
op i32 main(List<String> args) {
    // args[0] = nom du programme, args.len = nombre d'arguments
    return 0
}
```

---

## 7. Pointeurs, Null-Safety et gestion d'erreurs

Les modificateurs de type s'écrivent **en préfixe, collés au type**, et se lisent de gauche à droite.

### Pointeurs non-nuls (`*T`)

Un pointeur `*T` pointe **toujours** vers une valeur valide (jamais `NULL`) :

```crux
op void increment(*i32 p) {
    *p += 1
}

var i32 x = 10
var *i32 ptr = &x
increment(ptr)        // x vaut maintenant 11
```

Sur un pointeur vers un `type`, l'accès aux champs et méthodes se fait directement avec `.` (pas besoin de `->`) : `ptr.hit(10)`.

### Optionnels (`?T` et `?*T`)

Une valeur potentiellement absente utilise `?T` (ou `?*T` pour un pointeur nullable). Elle vaut soit une valeur de type `T`, soit `none`. On la déballe avec `else` :

```crux
var ?i32 trouve = none
var i32 valeur = trouve else 42    // 42 si none
```

### Gestion d'erreurs sans exceptions (`!T` + `catch`)

Une fonction susceptible d'échouer retourne `!T`. En cas d'échec, elle renvoie `error("message")` ; l'appelant gère explicitement l'erreur avec `catch` :

```crux
op !f64 diviser(f64 a, f64 b) {
    if (b == 0.0) {
        return error("division par zéro")
    }
    return a / b
}

op i32 main(List<String> args) {
    var f64 res = diviser(10.0, 0.0) catch err {
        print("Erreur : {err}\n")
        return 1
    }
    print("Résultat = {res}\n")
    return 0
}
```

Dans une fonction retournant déjà `!U`, on peut propager l'erreur directement avec `return err`.

---

## 8. Programmation orientée objet (`type`, `mixin`, `enum`, `extend`)

### Classes / Structures (`type`)

* **Visibilité binaire** : privé par défaut (`-` optionnel), public avec `+`.
* **`self.` obligatoire** dans les méthodes pour accéder aux champs et méthodes de l'instance.
* **Constructeur** : méthode portant exactement le nom du `type`.
* **Convention `to_s()`** : si un `type` définit `+op String to_s()`, il s'affiche automatiquement dans `print("{obj}")` et les chaînes interpolées.
* **Membres de classe (`static`)** : champs ou méthodes attachés au type lui-même (`Player.max_players`, `Player.guest()`).

```crux
type Point {
    +var f64 x
    +var f64 y
    +static const i32 DIMENSIONS = 2

    Point(f64 x = 0.0, f64 y = 0.0) {
        self.x = x
        self.y = y
    }

    +op void translate(f64 dx, f64 dy) {
        self.x += dx
        self.y += dy
    }

    +op String to_s() {
        return "({self.x}, {self.y})"
    }

    +static op Point origin() {
        return Point(0.0, 0.0)
    }
}
```

### Introspection compile-time

Tout `type` (ou instance) dispose de méthodes d'introspection résolues à la compilation :
* `Point.type_name()` → `"Point"` (`String`)
* `Point.field_count()` → nombre d'attributs (`u64`)
* `Point.fields()` → liste des noms de champs (`String`)
* `Point.methods()` → liste des noms de méthodes (`String`)

### Héritage simple (`type B : A`)

Un `type` peut hériter d'un seul parent :

```crux
type Entity {
    +const String name
}

type Player : Entity {
    -var i32 hp

    Player(String name, i32 hp) {
        self.name = name
        self.hp = hp
    }
}
```

### Mixins (`mixin` + `use`)

Les mixins permettent de composer proprement des comportements réutilisables sans héritage multiple :

```crux
mixin Damageable {
    -var i32 hp

    +op i32 get_hp() {
        return self.hp
    }

    +op void hit(i32 dmg) {
        self.hp -= dmg
    }
}

type Boss {
    use Damageable
    +const String title

    Boss(String title, i32 hp) {
        self.title = title
        self.hp = hp
    }
}
```

Deux **mixins standards** sont reconnus nativement par le compilateur :
* `use Equatable` : génère automatiquement la comparaison d'égalité (`==`, `!=`) champ par champ.
* `use Comparable` : génère la comparaison d'ordre (`<`, `<=`, `>`, `>=`) à partir de `cmp`.

### Énumérations (`enum`)

```crux
enum State { Idle, Running, Dead }

var State s = State.Running
switch (s) {
    case State.Idle { print("En attente\n") }
    case State.Running { print("En cours\n") }
    case State.Dead { print("Terminé\n") }
}
```

### Extensions (`extend`)

Ajoutez des méthodes à n'importe quel `type` existant ou type primitif :

```crux
extend i32 {
    +op bool is_even() {
        return self % 2 == 0
    }
}

var i32 n = 42
if (n.is_even()) {
    print("{n} est pair\n")
}
```

---

## 9. Collections natives

Toutes les collections sont génériques et disponibles **sans import** :

| Collection | Rôle | Membres principaux |
| :--- | :--- | :--- |
| `List<T>` | Tableau dynamique | `.push(v)`, `.pop() -> ?T`, `.peek() -> ?T`, `.reserve(cap)`, `.clear()`, `.is_empty()`, `.len`, `list[i]` |
| `Dict<K, V>` | Table de hachage | `.set(k, v)`, `.get(k) -> ?V`, `.has(k) -> bool`, `.remove(k) -> bool`, `.clear()`, `.is_empty()`, `.len` |
| `Set<T>` | Ensemble unique | `.add(v)`, `.has(v) -> bool`, `.remove(v) -> bool`, `.clear()`, `.is_empty()`, `.len` |
| `Stack<T>` | Pile LIFO | `.push(v)`, `.pop() -> ?T`, `.peek() -> ?T`, `.clear()`, `.is_empty()`, `.len` |
| `Queue<T>` | File FIFO | `.push(v)`, `.pop() -> ?T`, `.peek() -> ?T`, `.clear()`, `.is_empty()`, `.len` |

Exemple :

```crux
var List<i32> nums = List<i32>()
nums.reserve(100)
nums.push(10)
nums.push(20)
print("Premier = {nums[0]}, taille = {nums.len}\n")

var Dict<String, i32> scores = Dict<String, i32>()
scores.set("Alex", 42)
var i32 s = scores.get("Alex") else 0
print("Score Alex = {s}\n")
```

---

## 10. Entrées / Sorties (`fs` et `input`)

Disponibles sans import :

| Fonction | Signature | Description |
| :--- | :--- | :--- |
| `fs.read(path)` | `(String) -> !String` | Lit l'intégralité d'un fichier |
| `fs.write(path, content)` | `(String, String) -> !void` | Écrit (ou écrase) un fichier |
| `fs.exists(path)` | `(String) -> bool` | Vérifie l'existence d'un fichier |
| `input()` | `() -> !String` | Lit une ligne sur l'entrée standard (`stdin`) |

```crux
fs.write("notes.txt", "Bonjour Crux\n") catch err {
    print("Échec écriture : {err}\n")
    return 1
}

if (fs.exists("notes.txt")) {
    var String contenu = fs.read("notes.txt") catch err {
        print("Échec lecture : {err}\n")
        return 1
    }
    print("{contenu}")
}
```

---

## 11. Mémoire et arènes (`mem`)

Crux n'utilise **pas de Garbage Collector** :
1. Les primitives et `type` locaux sont alloués sur la **pile (stack)** par défaut.
2. Pour les allocations dynamiques temporaires (`String`, `List`, etc.), un bloc **`mem { ... }`** crée une **arène mémoire** dédiée. À la sortie du bloc, toute la mémoire allouée dans l'arène est libérée d'un seul coup en **O(1)** (avec un pool interne de chunks pour éviter les appels répétés au système).

```crux
for (i32 step in 0..10000) {
    mem {
        var List<i32> tmp = List<i32>()
        for (i32 i in 0..64) {
            tmp.push(i * step)
        }
        var String resume = "step={step} last={tmp[63]}"
        // Toute la mémoire de tmp et resume est libérée instantanément ici
    }
}
```

> **Bonne pratique :** ne faites pas échapper hors d'un bloc `mem { ... }` une référence ou une collection allouée à l'intérieur de ce bloc.

---

## 12. Modules (`import`) et bibliothèque standard (`std/`)

### Importer vos propres fichiers

```crux
import utils              // Charge ./utils.crx (relatif au fichier courant)
import "lib/helpers.crx"  // Chemin relatif explicite
```

Les imports sont dédupliqués automatiquement (un fichier importé plusieurs fois n'est chargé qu'une seule fois).

### Bibliothèque standard (`import std/<module>`)

#### `std/math`
Import : `import std/math` — fournit le type `Math` :
* Constantes : `Math.PI`, `Math.E`
* Flottants (`f64`) : `Math.abs(x)`, `Math.min(a, b)`, `Math.max(a, b)`, `Math.clamp(x, lo, hi)`, `Math.sqrt(x)`, `Math.pow(base, exp)`, `Math.sin(x)`, `Math.cos(x)`, `Math.floor(x)`, `Math.ceil(x)`
* Entiers (`i32`) : `Math.abs_i32(x)`, `Math.min_i32(a, b)`, `Math.max_i32(a, b)`, `Math.clamp_i32(x, lo, hi)`

#### `std/time`
Import : `import std/time` :
* Fonctions : `now_ns() -> i64`, `now_ms() -> i64`, `sleep_ms(i64 ms)`
* Type `Stopwatch` : `Stopwatch()`, `.reset()`, `.elapsed_ns() -> i64`, `.elapsed_ms() -> i64`

#### `std/random`
Import : `import std/random` :
* Type `Rng` (générateur xorshift64) : `Rng(u64 seed = 0)` (graine horloge si `0`), `.next_u64() -> u64`, `.range(i64 min, i64 max) -> i64` (bornes incluses), `.next_f64() -> f64` (`[0.0, 1.0)`), `.next_bool() -> bool`

#### `std/os`
Import : `import std/os` — fournit le type `Os` :
* `Os.env(String name) -> ?String` : lit une variable d'environnement
* `Os.cwd() -> String` : retourne le répertoire de travail courant
* `Os.exec(String cmd) -> i32` : exécute une commande shell et retourne son code de sortie
* `Os.exit(i32 code = 0)` : termine le processus immédiatement

---

## 13. Interopérabilité C (`extern "C"`)

Crux permet d'appeler directement des fonctions C sans wrapper complexe. Déclarez leurs signatures dans un bloc `extern "C" { ... }` et passez éventuellement les flags de liaison (`-l...`) à `crux build` / `crux run` :

```crux
extern "C" {
    op f64 hypot(f64 a, f64 b)
    op i32 puts(*u8 s)
}

op i32 main(List<String> args) {
    var f64 h = hypot(3.0, 4.0)
    var String msg = "hypot = {h}"
    puts(msg.cstr)
    return 0
}
```

Compilation avec une bibliothèque externe :

```bash
crux run mon_prog.crx -lm
```

*(Note : `-lm` est déjà lié automatiquement par `crux`, mais toute autre bibliothèque C comme `-lsqlite3` ou `-lSDL2` peut être passée de la même manière.)*

---

## 14. Outillage : formateur, LSP et mode `--release`

* **Formateur automatique (`crux fmt fichier.crx`)** : normalise l'indentation et l'espacement du code en place. Intégré à VS Code via *Format Document*.
* **Serveur LSP (`crux lsp`)** : alimente l'extension VS Code (`editors/vscode/`) avec diagnostics temps réel, complétion, hover, *Go to Definition*, *Outline* et *Signature Help*.
* **Mode `--release`** : active `-O3 -march=native -flto -DNDEBUG` côté C ainsi que les optimisations du codegen (constant folding, interpolation `String` en un seul buffer, `static inline` sur les petites fonctions).
