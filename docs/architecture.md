# Crux Compiler Architecture

The `crux` compiler is written in **C11** and follows a clean 5-stage pipeline, emitting readable C11 code that is silently compiled by `gcc`.

```text
file.crx
   │
   ▼
[1. Lexer]         src/lexer.c      → Splits source text into Tokens
   │
   ▼
[2. Parser]        src/parser.c     → Builds the Abstract Syntax Tree (AST) with panic-mode recovery
   │
   ▼
[3. Type Checker]  src/sema.c       → Validates types, null-safety (?T), errors (!T), visibility (+/-)
   │
   ▼
[4. C Codegen]     src/codegen.c    → Emits clean C11 + embeds the minimal Crux runtime
   │
   ▼
[5. C Backend]     gcc              → Compiles into an optimized native binary
```

Additional tooling modules share the same frontend:
* **`src/diag.c`**: Modern Rust/Clang-style diagnostics (source snippets, `^~~~`, ANSI colors, `help:` hints, Levenshtein suggestions, warnings, compact LSP mode).
* **`src/fmt.c`**: Automatic source code formatter (`crux fmt`).
* **`src/lsp.c`**: Built-in Language Server (`crux lsp`) for VS Code.

---

## Role of Each Component

### 0. Compiler Utilities (`src/arena.c`, `src/diag.c`)
* **Arena Allocator**: all AST and semantic type nodes are allocated in a compiler arena and freed in one call at the end of compilation (zero leaks, simple C code).
* **String Slices** (`{ const char* start; size_t length; }`): tokens point directly into the source buffer with zero `malloc`/`strdup` per token.

### 1. Lexer (`src/lexer.c`)
Converts `.crx` source text into a flat array of **Tokens** (`TOKEN_OP`, `TOKEN_VAR`, `TOKEN_IDENT`, `TOKEN_INT_LIT`, `TOKEN_LPAREN`, `TOKEN_NEWLINE`, etc.), each carrying its 1-based line and column.

### 2. Parser (`src/parser.c`)
**Recursive Descent** parser with precedence climbing for expressions (`*` before `+`, calls, member access `a.b`, indexing `a[i]`, `else`, `catch`). Produces the AST (`src/ast.h`) and uses panic-mode synchronization to avoid cascading syntax errors.

### 3. Semantic Analysis (`src/sema.c`)
Walks the AST in two passes to:
* Register all enums, mixins, types, extensions, and functions (allowing order-independent declarations).
* Resolve inheritance, mixin injection, and `Equatable`/`Comparable` checks.
* Enforce strict typing (reject `i32 + f64`), null-safety (`?T`), error handling (`!T` + `catch`), visibility (`+`/`-`), and warn on unused local variables.

### 4. C Code Generator (`src/codegen.c`)
Translates the validated AST into clean C11:
* `op i32 add(i32 a, i32 b)` → `static inline int32_t crx_add(int32_t a, int32_t b)`
* `mem { ... }` → local `CrxArena` backed by a reusable chunk pool, freed in O(1) on exit.
* `String` → `CrxString` (`{ const char* data; uint64_t len; }`), with single-buffer interpolation and constant folding.

### 5. Embedded C Runtime (`runtime/crux_runtime.h`)
A compact C header embedded into generated C files containing:
* `CrxArena` (chunk-pooled arena allocator).
* `CrxString`, fast ASCII `itoa`/`parse_i32`, and `print`.
* Built-in collections (`List<T>`, `Dict<K, V>`, `Set<T>`, `Stack<T>`, `Queue<T>`) and I/O helpers (`fs`, `input`, `time`, `random`, `os`).
