# Crux Roadmap

Crux is built in **functional milestones**: at the end of every version, we have a real compiler that compiles and runs `.crx` programs.

---

## Phase 0 — Foundations
- [x] Initial specification (`docs/spec.md`)
- [x] Compiler architecture & roadmap
- [x] `Makefile`, project layout, Git repository
- [x] VS Code extension (`editors/vscode/`) with configurable highlighting

## Phase 1 — v0.1: Procedural Core ("Hello World" compiles!)
- [x] Compiler C utilities: `Arena`, `StringSlice`, error reporting (line/column)
- [x] Full **Lexer** for all Crux tokens (including newlines)
- [x] **Parser** for: `op`, `var`, `const`, primitive types, arithmetic/boolean expressions, `if`/`else`, `for`, `return`, function calls, `print`
- [x] **Type Checker v0.1**: declaration checks, strict typing (zero implicit conversions) + explicit casts `f64(x)`
- [x] **C Codegen v0.1** + silent `gcc` invocation (`crux build` & `crux run`)
- [x] End-to-end test suite (`make test`)

## Phase 2 — v0.2: Memory, Strings & Safety
- [x] C Runtime: `CrxArena` (`mem { ... }` blocks) and `CrxString` (UTF-8 + `{expr}` interpolation)
- [x] Explicit pointers (`*T`, `&x`)
- [x] Null-safety (`?T`, `?*T`, `none`, `else` operator)
- [x] Error handling (`!T`, `catch`)
- [x] `enum` and `switch`

## Phase 3 — v0.3: Clean OOP & Batteries Included
- [x] `type`: fields, visibility (`+`/`-`), constructor, methods, mandatory `self.`, `to_s()` convention
- [x] Class members (`static`) + compile-time introspection (`type_name()`, `field_count()`, `fields()`, `methods()`)
- [x] Single inheritance (`type B : A`)
- [x] `mixin` + `use` + standard mixins (`Comparable`, `Equatable`)
- [x] `extend` (on `type` and primitive types such as `i32`)
- [x] Built-in collections: `List<T>`, `Dict<K, V>`, `Set<T>`, `Stack<T>`, `Queue<T>`
- [x] Basic I/O (`fs.read`, `fs.write`, `fs.exists`, `input()`)

## Phase 4 — v0.4: Multi-File Modules & C FFI
- [x] Module system (`import`) without `#include`
- [x] C interoperability (`extern "C" { ... }` + `String.cstr` + `-l<lib>` flags)
- [x] Full C FFI example (`examples/ffi_math.crx` with `-lm` + custom C library)

## Phase 5 — v0.5: Tooling & IDE Experience
- [x] Official Crux logo (SVG/PNG) + `.crx` file icon in VS Code
- [x] VS Code autocompletion snippets (`i8..i64`, `u8..u64`, `f32`/`f64`, `op`/`type`/`for`/`switch`/`mem` blocks)
- [x] Automatic formatter (`crux fmt`) + Format Document in VS Code
- [x] Built-in LSP server (`crux lsp`): live diagnostics (debounced), autocompletion, rich hover, Go-to-Definition, Outline, Signature Help + VS Code client (`extension.js`)

## Phase 6 — v0.6: Ergonomics & Standard Library (`std/`)
- [x] Default parameters in functions, methods, extensions, and constructors (`op void greet(String name = "world")`)
- [x] Compiler resolution for `import std/<module>`
- [x] `std/math`: `PI`, `E`, `abs`, `min`, `max`, `clamp`, `sqrt`, `pow`, `sin`, `cos`, `floor`, `ceil`
- [x] `std/time`: `now_ms()`, `now_ns()`, `sleep_ms()`, `type Stopwatch`
- [x] `std/random`: `Rng` (xorshift64), `range(min, max)`, `next_f64()`
- [x] Built-in `String` methods (`is_empty`, `contains`, `starts_with`, `ends_with`, `trim`, `split`, `parse_i32`, `parse_f64`)
- [x] `std/os`: `env()`, `exit()`, `cwd()`, `exec()`

## Phase 7 — v0.7: Performance, Optimizations & Benchmarks
- [x] `--release` mode on `crux build` / `crux run` (`-O3 -march=native -flto -DNDEBUG`)
- [x] C Codegen optimizations: constant folding, single-buffer `String` interpolation, `static inline` for small functions
- [x] Memory optimizations: arena chunk pool for `mem { ... }`, zero-leak audit (ASan/UBSan), minimal RAM footprint on `List`/`Dict`/`Set`
- [x] Multi-language benchmark suite (**Crux vs C / C++ / Rust / ZC / Go / Java / JS / Python / Lua / Ruby** — CPU time + peak RSS)

## Phase 8 — v0.8: Modern Diagnostics, English Codebase, Generics, Lambdas & Extended `std/`
- [x] Modern Rust/Clang-style diagnostics (`src/diag.c`): source snippet + `^~~~`, ANSI colors, `help:` hints, Levenshtein *"did you mean"* suggestions, parser panic-mode recovery, error limit, unused-variable warnings + English CLI & LSP
- [x] English documentation (`README.md`, `docs/`) and English C comments (`src/`, `runtime/`)
- [x] User-defined generics (`type Box<T>`, `op T max<T>(T a, T b)`) via monomorphization
- [x] Lambdas & function types (`op bool(i32)` / anonymous functions) + VS Code grammar update
- [x] Extended standard library: `std/json`, `std/net`, `std/thread`
