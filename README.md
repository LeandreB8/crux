# Crux

> Un langage compilé aussi rapide que le C, lisible, minimaliste, sûr et batteries incluses.

**Extension :** `.crx` · **Compilateur :** C11 (transpilation vers du C11 propre compilé par `gcc`)

---

## Présentation

**Crux** vise un équilibre rare : offrir **la vitesse et la sobriété mémoire du C** sans sacrifier **la lisibilité, la sûreté et le confort d'un langage moderne**.

### Particularités du langage
* **Minimaliste et cohérent** : une seule façon de faire chaque chose — un mot-clé devant chaque déclaration (`var`, `const`, `op`, `type`, `mixin`, `enum`, `extend`), une seule boucle `for`, visibilité binaire (`+` public / `-` privé par défaut), pas de `;` obligatoire, commentaires uniquement avec `//`.
* **Sûr par construction** : typage strict sans conversion implicite (`f64(x)`), **null-safety** (`*T` garanti non-nul, `?T` explicite), et **gestion d'erreurs sans exceptions** (`!T` + `catch`).
* **Mémoire déterministe sans Garbage Collector** : allocation sur la pile par défaut et **arènes mémoire `mem { ... }`** libérées instantanément en O(1) avec réutilisation de blocs.
* **Batteries incluses & FFI C directe** : `String` UTF-8 avec interpolation, collections natives (`List`, `Dict`, `Set`, `Stack`, `Queue`), I/O (`fs`, `input`), bibliothèque standard (`std/math`, `std/time`, `std/random`, `std/os`) et appels natifs vers toute bibliothèque C via `extern "C"`.

### Là où Crux excelle
* **Performance proche ou égale au C (`-O3`)** tout en conservant une **empreinte mémoire (RSS) souvent inférieure** à C, C++ et Rust.
* **Allocations temporaires intensives** : les arènes `mem { ... }` surpassent nettement `malloc`/`free` (jusqu'à **2× plus rapide** que le C sur notre benchmark d'arènes).
* **Traitement de chaînes, outils CLI, simulations et programmes système** : compilation native instantanée, binaire léger, zéro runtime lourd.

---

## Exemple rapide

```crux
type Player {
    +const String name
    -var i32 hp

    Player(String name, i32 hp = 100) {
        self.name = name
        self.hp = hp
    }

    +op void hit(i32 dmg) {
        self.hp -= dmg
    }

    +op String to_s() {
        return "{self.name} ({self.hp} HP)"
    }
}

op i32 main(List<String> args) {
    var Player p = Player("Alex")
    p.hit(25)
    print("{p}\n")
    return 0
}
```

---

## Benchmarks

Crux (`--release`) est comparé à **C (`gcc -O3`)**, **C++ (`g++ -O3`)**, **Rust (`rustc -O3`)** et **ZC** sur 6 benchmarks (100 exécutions chacun, temps médian et pic mémoire RSS moyen, référence `C = 1.00×`) :

| Benchmark | Crux (`--release`) vs C (temps) | Crux vs C (RAM / RSS) |
| :--- | ---: | ---: |
| `sieve` (crible N = 1 000 000) | `1.13×` (2.27 ms) | **`0.96×`** (2952 Ko) |
| `fib` (Fibonacci récursif `fib(38)`) | `1.00×` (63.82 ms) | **`0.93×`** (1966 Ko) |
| `particles` (simulation POO 5 000 × 100) | `1.04×` (0.87 ms) | **`0.95×`** (2190 Ko) |
| `hashmap` (150 000 insertions + lookups) | `1.00×` (8.95 ms) | `1.00×` (5154 Ko) |
| `strings` (50 000 lignes CSV `trim`/`split`/`parse`) | **`0.80×`** (3.23 ms) | **`0.87×`** (1972 Ko) |
| `arenas` (30 000 allocations temporaires `mem {}`) | **`0.47×`** (2.27 ms) | **`0.94×`** (1975 Ko) |

👉 Voir les tableaux complets et la méthodologie dans [**`docs/benchmarks.md`**](docs/benchmarks.md).

---

## Prérequis & Installation

### Prérequis
* **Linux** (ou environnement POSIX compatible)
* **`gcc`** (support C11) et **`make`**
* Optionnel : `python3` pour lancer la suite de benchmarks multi-langages (`benchmarks/run_benchmarks.py`)

### Compilation du compilateur

```bash
git clone <url-du-depot> crux
cd crux
make            # Compile l'exécutable ./crux
make test       # Lance la suite de tests end-to-end
```

### Rendre `crux` disponible partout (optionnel)

Ajoutez le dossier du projet à votre `PATH` (dans `~/.bashrc` ou `~/.zshrc`) :

```bash
export PATH="/chemin/vers/crux:$PATH"
```

> **Note :** `crux` résout automatiquement `import std/<module>` depuis le dossier `std/` situé à côté de l'exécutable (ou via la variable d'environnement `CRUX_STD_PATH`).

---

## Utilisation du CLI

```bash
crux run fichier.crx                 # Compile et exécute (mode -O2)
crux run --release fichier.crx       # Compile et exécute en mode optimisé (-O3 -march=native -flto)
crux build fichier.crx               # Produit un binaire natif
crux build --release fichier.crx     # Produit un binaire natif optimisé
crux build app.crx -lsqlite3         # Passe des flags supplémentaires au linker C
crux check fichier.crx               # Vérifie syntaxe et types sans générer de binaire
crux fmt fichier.crx                 # Formate le code source en place
crux emit-c fichier.crx              # Affiche le code C11 généré (debug)
crux lsp                             # Lance le serveur LSP (utilisé par VS Code)
```

---

## Extension VS Code

Crux inclut une extension VS Code complète dans [`editors/vscode/`](editors/vscode/README.md) avec :
* Coloration syntaxique (personnalisable par catégorie dans `settings.json`) et icône des fichiers `.crx`
* Snippets d'autocomplétion (`op`, `type`, `for`, `switch`, `mem`, types primitifs…)
* **Serveur LSP intégré (`crux lsp`)** : diagnostics temps réel, autocomplétion, survol (hover), *Go to Definition*, *Outline* et *Signature Help*
* Formatage automatique via `crux fmt` (*Format Document*)

### Installation locale

Créez un lien symbolique dans le dossier d'extensions de VS Code puis rechargez la fenêtre (`Ctrl+Shift+P` → `Developer: Reload Window`) :

```bash
ln -s "$(pwd)/editors/vscode" ~/.vscode/extensions/crux-lang
```

Si `crux` n'est pas dans votre `PATH`, renseignez son chemin dans les paramètres VS Code :

```json
{
  "crux.compilerPath": "/chemin/vers/crux/crux"
}
```

---

## Documentation

* [**Guide complet du langage (`docs/guide.md`)**](docs/guide.md) — Syntaxe, types, POO, collections, mémoire, `std/`, FFI C
* [**Benchmarks (`docs/benchmarks.md`)**](docs/benchmarks.md) — Comparatif détaillé vitesse & mémoire face à C, C++, Rust et ZC
* [**Spécification de référence (`docs/spec.md`)**](docs/spec.md) — Règles syntaxiques et sémantiques condensées
* [**Architecture du compilateur (`docs/architecture.md`)**](docs/architecture.md) — Pipeline Lexer → Parser → Sema → Codegen C
* [**Feuille de route (`docs/roadmap.md`)**](docs/roadmap.md) — Historique des jalons (v0.1 → v0.7)

---

## Structure du projet

```text
crux/
├── src/                # Compilateur Crux en C11 (lexer, parser, AST, sema, codegen, fmt, lsp)
├── runtime/            # Runtime C minimal embarqué (arènes mem, String, collections, I/O)
├── std/                # Bibliothèque standard Crux (math, time, random, os)
├── docs/               # Guide complet, spécification, architecture, benchmarks, roadmap
├── examples/           # Programmes d'exemple (.crx)
├── tests/              # Suite de tests end-to-end (`make test`)
├── benchmarks/         # Suite de benchmarks multi-langages
├── editors/vscode/     # Extension VS Code (grammaire, snippets, client LSP)
└── Makefile            # Build du compilateur
```
