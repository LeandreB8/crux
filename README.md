# Crux

> A compiled language as fast as C — readable, minimalist, safe, and batteries-included.

**File extension:** `.crx` · **Compiler:** C11 (transpiles to clean C11 compiled by `gcc`)

---

## Overview

**Crux** aims for a rare balance: delivering **the speed and low memory footprint of C** without sacrificing **readability, safety, and modern developer ergonomics**.

### Key Features
* **Minimalist and consistent**: one clear way to do each thing — a keyword before every declaration (`var`, `const`, `op`, `type`, `mixin`, `enum`, `extend`), a single `for` loop, binary visibility (`+` public / `-` private by default), no mandatory `;`, and `//`-only comments.
* **Safe by construction**: strict typing with zero implicit conversions (`f64(x)`), **null-safety** (`*T` guaranteed non-null, explicit `?T`), and **exception-free error handling** (`!T` + `catch`).
* **Deterministic memory without a Garbage Collector**: stack allocation by default and **`mem { ... }` memory arenas** freed in O(1) with internal chunk pooling.
* **Batteries included & direct C FFI**: native UTF-8 `String` with interpolation, built-in collections (`List`, `Dict`, `Set`, `Stack`, `Queue`), I/O (`fs`, `input`), standard library (`std/math`, `std/time`, `std/random`, `std/os`, `std/json`, `std/net`, `std/thread`), generics, lambdas (`op Ret(Params)`), and direct calls to any C library via `extern "C"`.

### Where Crux Excels
* **C-level (`gcc -O3`) performance** with a **memory footprint (RSS) often lower** than C, C++, and Rust.
* **Intensive temporary allocations**: `mem { ... }` arenas significantly outperform `malloc`/`free` (over **2× faster** than C on our arena benchmark).
* **String processing, CLI tools, simulations, and systems utilities**: instant native compilation, tiny binaries, zero heavy runtime.

---

## Quick Example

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

Crux (`--release`) is benchmarked against **C (`gcc -O3`)**, **C++ (`g++ -O3`)**, **Rust (`rustc -O3`)**, and **ZC** across 6 workloads (100 runs each, median time and average peak RSS, baseline `C = 1.00×`):

| Benchmark | Crux (`--release`) vs C (Time) | Crux vs C (RAM / RSS) |
| :--- | ---: | ---: |
| `sieve` (Sieve of Eratosthenes N = 1,000,000) | `1.13×` (2.27 ms) | **`0.96×`** (2952 KB) |
| `fib` (Recursive Fibonacci `fib(38)`) | `1.00×` (63.82 ms) | **`0.93×`** (1966 KB) |
| `particles` (OOP physics sim 5,000 × 100) | `1.04×` (0.87 ms) | **`0.95×`** (2190 KB) |
| `hashmap` (150,000 inserts + lookups) | `1.00×` (8.95 ms) | `1.00×` (5154 KB) |
| `strings` (50,000 CSV lines `trim`/`split`/`parse`) | **`0.80×`** (3.23 ms) | **`0.87×`** (1972 KB) |
| `arenas` (30,000 temporary `mem {}` allocations) | **`0.47×`** (2.27 ms) | **`0.94×`** (1975 KB) |

👉 See full tables and methodology in [**`docs/benchmarks.md`**](docs/benchmarks.md).

---

## Prerequisites & Installation

### Prerequisites
* **Linux** (or compatible POSIX environment)
* **`gcc`** (C11 support) and **`make`**
* Optional: `python3` to run the multi-language benchmark suite (`benchmarks/run_benchmarks.py`)

### Build the Compiler

```bash
git clone <repo-url> crux
cd crux
make            # Builds the ./crux executable
make test       # Runs the end-to-end test suite
```

### Make `crux` Available Everywhere (Optional)

Create a symlink in `~/.local/bin` (usually already in `PATH` across bash, zsh, fish, and VS Code):

```bash
ln -sf "$(pwd)/crux" ~/.local/bin/crux
```

> **Note:** `crux` automatically resolves `import std/<module>` from the `std/` directory next to the real `crux` binary (or via the `CRUX_STD_PATH` environment variable).

---

## CLI Usage

```bash
crux run file.crx                 # Compile and run (-O2)
crux run --release file.crx       # Compile and run with optimizations (-O3 -march=native -flto)
crux build file.crx               # Build a native binary
crux build --release file.crx     # Build an optimized native binary
crux build app.crx -lsqlite3      # Pass extra flags to the C linker
crux check file.crx               # Check syntax and types without building
crux fmt file.crx                 # Format a Crux source file in place
crux emit-c file.crx              # Print generated C11 code (debug)
crux lsp                          # Start the Language Server (used by VS Code)
```

---

## VS Code Extension

Crux ships with a full VS Code extension in [`editors/vscode/`](editors/vscode/README.md) featuring:
* Configurable syntax highlighting and `.crx` file icon
* Snippets (`op`, `type`, `for`, `switch`, `mem`, primitive types…)
* **Built-in Language Server (`crux lsp`)**: live diagnostics (errors & warnings), autocompletion, hover docs, *Go to Definition*, *Outline*, and *Signature Help*
* Automatic formatting via `crux fmt` (*Format Document*)

### Local Installation

Create a symlink in VS Code's extensions folder and reload the window (`Ctrl+Shift+P` → `Developer: Reload Window`):

```bash
ln -s "$(pwd)/editors/vscode" ~/.vscode/extensions/crux-lang
```

If `crux` is not in your `PATH`, set its path in VS Code settings:

```json
{
  "crux.compilerPath": "/path/to/crux/crux"
}
```

---

## Documentation

* [**Complete Language Guide (`docs/guide.md`)**](docs/guide.md) — Syntax, types, OOP, collections, arenas, `std/`, C FFI
* [**Benchmarks (`docs/benchmarks.md`)**](docs/benchmarks.md) — Speed & RSS comparison against C, C++, Rust, and ZC
* [**Language Specification (`docs/spec.md`)**](docs/spec.md) — Concise syntax & semantics reference
* [**Compiler Architecture (`docs/architecture.md`)**](docs/architecture.md) — Lexer → Parser → Sema → C Codegen pipeline
* [**Roadmap (`docs/roadmap.md`)**](docs/roadmap.md) — Milestones and progress (v0.1 → v0.8)

---

## Project Layout

```text
crux/
├── src/                # Crux compiler in C11 (lexer, parser, AST, sema, diag, codegen, fmt, lsp)
├── runtime/            # Minimal embedded C runtime (mem arenas, String, collections, I/O)
├── std/                # Crux standard library (math, time, random, os, json, net, thread)
├── docs/               # Complete guide, specification, architecture, benchmarks, roadmap
├── examples/           # Example Crux programs (.crx)
├── tests/              # End-to-end test suite (`make test`)
├── benchmarks/         # Multi-language benchmark suite
├── editors/vscode/     # VS Code extension (grammar, snippets, LSP client)
└── Makefile            # Compiler build
```
