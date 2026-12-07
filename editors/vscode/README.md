# Extension VS Code pour Crux (`.crx`)

Fournit la coloration syntaxique, l'auto-fermeture des blocs et les commentaires `//` pour les fichiers `.crx`.

## Installation locale (Linux / macOS)

Crée un lien symbolique vers le dossier d'extensions de VS Code puis redémarre VS Code (`Ctrl+Shift+P` → `Developer: Reload Window`) :

```bash
ln -s /home/leandreb/programmation/crux/editors/vscode ~/.vscode/extensions/crux-lang
```

## Personnaliser les couleurs facilement

Par défaut, l'extension utilise les couleurs de ton thème VS Code.  
Pour personnaliser chaque catégorie de Crux indépendamment, ajoute ce bloc dans ton `settings.json` VS Code (`Ctrl+Shift+P` → `Preferences: Open User Settings (JSON)`) :

```json
"editor.tokenColorCustomizations": {
  "textMateRules": [
    {
      "name": "Crux - var",
      "scope": "storage.type.binding.var.crux",
      "settings": { "foreground": "#569CD6", "fontStyle": "bold" }
    },
    {
      "name": "Crux - const",
      "scope": "storage.type.binding.const.crux",
      "settings": { "foreground": "#4FC1FF", "fontStyle": "bold" }
    },
    {
      "name": "Crux - op (fonctions/méthodes)",
      "scope": "storage.type.function.op.crux",
      "settings": { "foreground": "#C586C0", "fontStyle": "bold" }
    },
    {
      "name": "Crux - public (+)",
      "scope": "storage.modifier.visibility.public.crux",
      "settings": { "foreground": "#4EC9B0", "fontStyle": "bold" }
    },
    {
      "name": "Crux - privé (-)",
      "scope": "storage.modifier.visibility.private.crux",
      "settings": { "foreground": "#F44747", "fontStyle": "bold" }
    },
    {
      "name": "Crux - types primitifs (i32, f64, bool...)",
      "scope": "support.type.primitive.crux",
      "settings": { "foreground": "#4EC9B0" }
    },
    {
      "name": "Crux - types natifs (String, List, Map, Set)",
      "scope": "support.type.builtin.crux",
      "settings": { "foreground": "#DCDCAA" }
    },
    {
      "name": "Crux - mot-clé mem",
      "scope": "keyword.other.memory.crux",
      "settings": { "foreground": "#CE9178", "fontStyle": "bold" }
    },
    {
      "name": "Crux - modificateurs ? et !",
      "scope": "keyword.operator.type-modifier.crux",
      "settings": { "foreground": "#FF8C00", "fontStyle": "bold" }
    }
  ]
}
```
