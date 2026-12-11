# Spécification du langage Crux (v0.1 — Brouillon de référence)

Ce document définit les règles syntaxiques et sémantiques officielles du langage **Crux** (`.crx`).

---

## 1. Philosophie & Règles fondamentales

1. **Une seule façon de faire chaque chose** (une seule boucle `for`, un seul commentaire `//`, un seul système de visibilité `+`/`-`, un mot-clé devant chaque déclaration).
2. **Typage strict sans conversion implicite** : aucune conversion silencieuse (ex: `i32 + f64` est une erreur de compilation). Conversion explicite via le nom du type : `f64(x)`.
3. **Null-Safety** : aucune valeur ni pointeur ne peut être `null` par défaut. Les valeurs potentiellement absentes utilisent `?Type` et doivent être déballées avant usage.
4. **Zéro exception** : les fonctions pouvant échouer retournent `!Type` et sont gérées explicitement avec `catch`.
5. **Visibilité binaire** : privé par défaut (`-` optionnel), public avec `+`.
6. **Batteries incluses** : `String`, `List<T>`, `Dict<K, V>`, `Set<T>`, `Stack<T>`, `Queue<T>`, `print`, I/O de base (`fs`) sont disponibles sans import. `import` ne sert qu'aux modules de votre projet.

---

## 2. Syntaxe lexicale

* **Extension de fichier** : `.crx` (encodage UTF-8).
* **Fin d'instruction** : retour à la ligne (pas de `;` obligatoire).
* **Blocs** : délimités par `{ ... }`.
* **Commentaires** : uniquement sur une ligne avec `//`.
* **Mots-clés réservés** :
  `var`, `const`, `op`, `type`, `mixin`, `enum`, `extend`, `use`, `import`, `extern`, `mem`, `static`,
  `if`, `else`, `for`, `in`, `switch`, `case`, `default`, `break`, `continue`, `return`,
  `catch`, `self`, `none`, `true`, `false`, `void`.

---

## 3. Types

### 3.1 Types primitifs (tailles explicites)

| Catégorie | Types |
| :--- | :--- |
| Entiers signés | `i8`, `i16`, `i32`, `i64` |
| Entiers non signés | `u8`, `u16`, `u32`, `u64` |
| Flottants | `f32`, `f64` |
| Autres | `bool`, `char`, `void` (retour de fonction uniquement) |

### 3.2 Modificateurs de type (en préfixe)

Les modificateurs se lisent **de gauche à droite** et sont collés au type :

* `*T` : pointeur **garanti non-nul** vers `T`. Adresse obtenue avec `&x`, déréférencement avec `*ptr` (et accès direct aux champs via `ptr.champ`).
* `?T` : optionnel — contient une valeur de type `T` ou `none`.
* `?*T` : pointeur pouvant être vide (`none`, transpilation directe en `T*` avec `NULL` vérifié à la compilation).
* `!T` : résultat faillible (uniquement en retour d'`op`) — contient une valeur de type `T` ou une erreur.

### 3.3 Types natifs (« Batteries incluses »)

* `String` : chaîne UTF-8 sécurisée représentée en C par `{ const char* data; uint64_t len; }` avec `\0` final caché (longueur $O(1)$ + compatible FFI C sans copie).
* `List<T>` : tableau dynamique typé.
* `Dict<K, V>` : table de hachage clé → valeur générique.
* `Set<T>` : ensemble générique de valeurs uniques.
* `Stack<T>` : pile LIFO typée.
* `Queue<T>` : file FIFO typée.

### 3.4 Conversions explicites

La conversion d'un type vers un autre utilise la syntaxe d'appel de type :

```crux
var i32 a = 5
var f64 b = f64(a) + 2.5
```

---

## 4. Variables & Constantes

Toute déclaration commence par `var` (modifiable) ou `const` (immuable), suivi du type, puis du nom :

```crux
const f64 PI = 3.14159
var i32 count = 0
var *i32 ptr = &count
var ?i32 maybe = none
```

---

## 5. Fonctions & Méthodes (`op`)

Toute fonction ou méthode commence par `op`, suivi du type de retour, du nom et des paramètres :

```crux
op i32 add(i32 a, i32 b) {
    return a + b
}

op void say_hi(String name = "monde") {
    print("Salut {name} !\n")
}
```

Les paramètres peuvent avoir des **valeurs par défaut** (sur les fonctions, méthodes, extensions et constructeurs) ; tous les paramètres avec valeur par défaut doivent être placés à la fin de la liste.

### Point d'entrée `main`

```crux
op i32 main(List<String> args) {
    // args.len équivaut à argc, args[i] équivaut à argv[i]
    return 0
}
```

---

## 6. Structures de contrôle

Les conditions de `if`, `for` et `switch` sont **toujours entre parenthèses**. Le `else` se place sur une nouvelle ligne après `}`.

### 6.1 Conditions (`if` / `else` et `switch`)

```crux
if (x > 0) {
    print("positif\n")
}
else {
    print("nul ou négatif\n")
}

switch (state) {
    case State.Idle { print("attente\n") }
    case State.Running { print("actif\n") }
    default { print("autre\n") }
}
```

### 6.2 Boucle unique (`for`)

Quatre formes, toutes avec `for (...)` :

```crux
for (i32 i in 0..10) { ... }        // Plage (0 inclus à 10 exclu)
for (String arg in args) { ... }    // Itération sur collection
for (count < 5) { count += 1 }      // Boucle conditionnelle (équivalent while)
for () { break }                    // Boucle infinie
```

`break` et `continue` sont supportés.

---

## 7. Null-Safety & Gestion d'erreurs

### 7.1 Optionnels (`?T`)

```crux
var ?i32 maybe = none
var i32 value = maybe else 42       // Valeur par défaut si none
```

### 7.2 Erreurs (`!T` + `catch`)

```crux
op !String load_file(String path) {
    var String data = fs.read(path) catch err {
        return err
    }
    return data
}
```

---

## 8. POO : `type`, `mixin`, `enum` et `extend`

* **Visibilité** :
  * `-` ou rien = privé (accessible uniquement dans les méthodes du `type`).
  * `+` = public (lecture/écriture pour `+var`, lecture seule pour `+const`, appelable de l'extérieur pour `+op`).
  * Pour un attribut lisible publiquement mais modifiable uniquement en interne : attribut privé `-var` + méthode publique `+op`.
* **`self` obligatoire** : dans toute méthode, l'accès aux attributs ou méthodes de l'instance doit passer par `self.`.
* **Constructeur** : méthode portant le même nom que le `type`.
* **Convention `to_s()`** : si un `type` définit `+op String to_s()`, il est automatiquement utilisable dans `print` et l'interpolation `{...}`.
* **Héritage simple** : `type Enfant : Parent { ... }` (1 parent maximum).
* **Mixins** : définis avec `mixin Nom { ... }` et inclus dans un `type` avec `use Nom`.
* **Extensions** : `extend Type { ... }` permet d'ajouter des méthodes à un `type` existant ou à un type primitif (`extend i32 { ... }`).

```crux
enum State { Idle, Running, Dead }

mixin Damageable {
    -var i32 hp

    +op i32 get_hp() {
        return self.hp
    }

    +op void hit(i32 dmg) {
        self.hp -= dmg
    }
}

type Entity {
    +const String name
}

type Player : Entity {
    use Damageable
    -var i32 score = 0

    Player(String name, i32 hp) {
        self.name = name
        self.hp = hp
    }

    +op String to_s() {
        return "{self.name} ({self.hp} HP)"
    }
}

extend i32 {
    +op bool is_even() {
        return self % 2 == 0
    }
}
```

---

## 9. Affichage (`print`) & Interpolation

`print` n'ajoute **pas** de saut de ligne automatique (`\n` explicite). Les expressions entre `{...}` dans une chaîne sont interpolées et vérifiées à la compilation :

```crux
print("Joueur {p.name} : {p.get_hp()} HP\n")
```

---

## 10. Mémoire (`mem`) & FFI C (`extern "C"`)

* **Pile (Stack)** par défaut pour les primitives et petites structures.
* **Arènes mémoire (`mem`)** : tout objet alloué dynamiquement dans un bloc `mem { ... }` est libéré instantanément en $O(1)$ à la sortie du bloc.

```crux
mem {
    var List<i32> tmp = List<i32>()
    tmp.push(10)
}
```

* **Modules (`import`)** :
  * `import "fichier.crx"` ou `import nom` (chemin relatif au fichier courant)
  * `import std/<module>` (résolu automatiquement depuis `$CRUX_STD_PATH`, `<dossier_crux>/std/` ou `./std/`)

* **Interopérabilité C** :

```crux
extern "C" {
    op i32 puts(*u8 s)
}
```
