# Crux

> Un langage compilé aussi rapide que le C, lisible, minimaliste, sûr et batteries incluses.

**Extension de fichier :** `.crx`  
**Compilation :** Transpilation vers du C propre, compilé silencieusement par `gcc` ou `clang`.

---

## Exemple rapide

```crux
type Player {
    +const String name
    -var i32 hp

    Player(String name, i32 hp) {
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
    var Player p = Player("Alex", 100)
    p.hit(25)
    print("{p}\n")
    return 0
}
```

---

## Compiler le compilateur Crux

Prérequis : `gcc` (ou `clang`) et `make`.

```bash
make            # Compile l'exécutable ./crux
make test       # Lance la suite de tests
make clean      # Nettoie les fichiers générés
```

## Documentation

* [Spécification du langage (`docs/spec.md`)](docs/spec.md)
* [Architecture du compilateur (`docs/architecture.md`)](docs/architecture.md)
* [Feuille de route (`docs/roadmap.md`)](docs/roadmap.md)
* [Cahier des charges initial (`cahier_des_charges.md`)](cahier_des_charges.md)
* [Extension VS Code (`editors/vscode/README.md`)](editors/vscode/README.md)

## Structure du projet

```text
crux/
├── docs/               # Spécification, architecture, roadmap
├── src/                # Code source C du compilateur crux
├── runtime/            # Runtime C minimal (arènes mémoire, String, List...)
├── examples/           # Programmes d'exemple en Crux (.crx)
├── tests/              # Tests unitaires et end-to-end
├── editors/vscode/     # Extension VS Code (coloration syntaxique configurable)
└── Makefile            # Build du compilateur C
```
