# Complete Crux Language Guide

Welcome to the official documentation for **Crux** (`.crx`). This guide covers the entire language, from core syntax to arena memory management, the standard library, and C interoperability.

---

## Table of Contents

1. [Getting Started & CLI](#1-getting-started--cli)
2. [Core Syntax](#2-core-syntax)
3. [Types, Variables & Constants](#3-types-variables--constants)
4. [Strings (`String`) & `print`](#4-strings-string--print)
5. [Operators & Control Flow](#5-operators--control-flow)
6. [Functions (`op`) & Default Parameters](#6-functions-op--default-parameters)
7. [Pointers, Null-Safety & Error Handling](#7-pointers-null-safety--error-handling)
8. [Object-Oriented Programming (`type`, `mixin`, `enum`, `extend`)](#8-object-oriented-programming-type-mixin-enum-extend)
9. [Built-in Collections](#9-built-in-collections)
10. [Input / Output (`fs` & `input`)](#10-input--output-fs--input)
11. [Memory & Arenas (`mem`)](#11-memory--arenas-mem)
12. [Modules (`import`) & Standard Library (`std/`)](#12-modules-import--standard-library-std)
13. [C Interoperability (`extern "C"`)](#13-c-interoperability-extern-c)
14. [Tooling: Formatter, LSP & `--release` Mode](#14-tooling-formatter-lsp--release-mode)

---

## 1. Getting Started & CLI

A minimal program (`hello.crx`):

```crux
op i32 main(List<String> args) {
    print("Hello from Crux!\n")
    return 0
}
```

Running and building:

```bash
crux run hello.crx                 # Compile and run
crux build hello.crx               # Build native binary ./hello
crux build --release hello.crx     # Build with -O3 -march=native -flto -DNDEBUG
crux check hello.crx               # Check syntax and types without building
crux fmt hello.crx                 # Format source file in place
crux emit-c hello.crx              # Print generated C11 code
```

---

## 2. Core Syntax

Crux follows the rule **"one clear way to do each thing"**:

* **File extension**: `.crx` (UTF-8 encoded).
* **Statement terminator**: newline (no mandatory `;`).
* **Blocks**: delimited by `{ ... }`.
* **Comments**: single-line only with `//` (no `/* ... */`).
* **Keyword before every declaration**: `var`, `const`, `op`, `type`, `mixin`, `enum`, `extend`, `import`, `extern`.
* **Reserved keywords**:
  `var`, `const`, `op`, `type`, `mixin`, `enum`, `extend`, `use`, `import`, `extern`, `mem`, `static`, `if`, `else`, `for`, `in`, `switch`, `case`, `default`, `break`, `continue`, `return`, `catch`, `self`, `none`, `true`, `false`, `void`.

---

## 3. Types, Variables & Constants

### Declarations

The **type always precedes the name**:

```crux
var i32 count = 0             // Mutable variable
const f64 PI = 3.14159        // Immutable constant
var bool active = true
var char letter = 'A'
```

### Primitive Types

All numeric types have explicit bit widths:

| Category | Types |
| :--- | :--- |
| Signed integers | `i8`, `i16`, `i32`, `i64` |
| Unsigned integers | `u8`, `u16`, `u32`, `u64` |
| Floating point | `f32`, `f64` |
| Other | `bool`, `char`, `void` (`op` return type only) |

### Strict Typing & Explicit Casts

There are **zero implicit conversions** between numeric types (e.g. `i32 + f64` is a compile-time error). Convert explicitly using the target type name:

```crux
var i32 a = 5
var f64 b = f64(a) + 2.5
var i32 truncated = i32(b)    // 7
```

---

## 4. Strings (`String`) & `print`

### Representation & Interpolation

`String` is a native UTF-8 string storing its byte length (`.len` in O(1)) with a hidden trailing `\0` byte for zero-copy C FFI via `.cstr`.

Any expression inside `{...}` in a `String` literal is interpolated and type-checked at compile time:

```crux
var String name = "Crux"
var i32 minor = 7
var String msg = "{name} v0.{minor}"
```

`print(...)` outputs without an automatic newline (use `\n` explicitly):

```crux
print("{msg}\n")
```

### Native `String` Properties & Methods

Available everywhere without any `import`:

| Member | Return | Description |
| :--- | :--- | :--- |
| `s.len` | `u64` | Length in bytes (O(1)) |
| `s.cstr` | `*u8` | NUL-terminated C pointer (zero copy) |
| `s.is_empty()` | `bool` | True if `s.len == 0` |
| `s.contains(sub)` | `bool` | True if `sub` occurs in `s` |
| `s.starts_with(pre)` | `bool` | True if `s` starts with `pre` |
| `s.ends_with(suf)` | `bool` | True if `s` ends with `suf` |
| `s.trim()` | `String` | Strips leading and trailing whitespace |
| `s.split(sep)` | `List<String>` | Splits string by separator `sep` |
| `s.parse_i32()` | `!i32` | Parses as `i32` (fallible, handle with `catch`) |
| `s.parse_f64()` | `!f64` | Parses as `f64` (fallible, handle with `catch`) |

Example:

```crux
var String line = "  10, 20, 30  "
var List<String> parts = line.trim().split(",")
var i32 sum = 0

for (String p in parts) {
    var i32 n = p.trim().parse_i32() catch err {
        print("Parse error: {err}\n")
        return 1
    }
    sum += n
}
print("Sum = {sum}\n")
```

---

## 5. Operators & Control Flow

### Operators

* Arithmetic: `+`, `-`, `*`, `/`, `%`
* Compound assignment: `=`, `+=`, `-=`, `*=`, `/=`
* Comparison: `==`, `!=`, `<`, `<=`, `>`, `>=`
* Logical: `&&`, `||`, `!`
* Address-of / dereference: `&x`, `*ptr`

### Conditionals: `if` / `else`

Parentheses around conditions are mandatory. `else` is placed **on a new line** after `}`:

```crux
if (score >= 100) {
    print("Victory!\n")
}
else if (score >= 50) {
    print("Well played\n")
}
else {
    print("Try again\n")
}
```

### Multi-way Branching: `switch`

Each `case` has its own `{ ... }` block (no implicit fallthrough). Switches on `enum` values are checked for **exhaustiveness** at compile time:

```crux
switch (code) {
    case 200 { print("OK\n") }
    case 404 { print("Not Found\n") }
    default { print("Code {code}\n") }
}
```

### The Single Loop: `for`

Crux has one loop keyword (`for`) with four forms:

```crux
// 1. Integer range (0 inclusive to 10 exclusive)
for (i32 i in 0..10) {
    print("{i} ")
}

// 2. Collection iteration
for (String arg in args) {
    print("{arg}\n")
}

// 3. Condition loop (while equivalent)
var i32 n = 5
for (n > 0) {
    n -= 1
}

// 4. Infinite loop
for () {
    break
}
```

`break` and `continue` work in all forms of `for`.

---

## 6. Functions (`op`) & Default Parameters

Every function starts with `op`, followed by return type (`void` if none), name, and parameters:

```crux
op i32 add(i32 a, i32 b) {
    return a + b
}

op void greet(String name = "world", i32 times = 1) {
    for (i32 i in 0..times) {
        print("Hello {name}!\n")
    }
}
```

Parameters with default values must be placed **at the end** of the parameter list. Default parameters work on functions, methods, extensions, and constructors.

### Entry Point `main`

```crux
op i32 main(List<String> args) {
    // args[0] = program name, args.len = argument count
    return 0
}
```

### Function Types & Lambdas (`op Ret(P1, P2)`)

Functions are first-class values in Crux. A function type uses the prefix keyword `op` followed by the return type and parameter types:

```crux
op i32 apply(op i32(i32) f, i32 x) {
    return f(x)
}

op i32 square(i32 n) {
    return n * n
}

op i32 main(List<String> args) {
    var op i32(i32) triple = op i32(i32 n) { return n * 3 }
    print("{apply(triple, 7)}\n")                       // 21
    print("{apply(op i32(i32 n) { return n + 1 }, 9)}\n") // 10
    print("{apply(square, 6)}\n")                       // 36
    return 0
}
```

### User-Defined Generics (`<T, ...>`)

Both `type` and `op` declarations support generic type parameters, compiled via **monomorphization** (zero runtime overhead):

```crux
type Box<T> {
    +var T value

    Box(T value) {
        self.value = value
    }

    +op T get() {
        return self.value
    }
}

op T max_val<T>(T a, T b) {
    if (a > b) {
        return a
    }
    return b
}

op i32 main(List<String> args) {
    var Box<i32> b = Box<i32>(42)
    var f64 m = max_val<f64>(3.5, 1.2)
    print("{b.get()} {m}\n")
    return 0
}
```

---

## 7. Pointers, Null-Safety & Error Handling

Type modifiers are written as **prefixes attached to the type**, read left-to-right.

### Non-Null Pointers (`*T`)

A `*T` pointer **always** points to a valid value (never `NULL`):

```crux
op void increment(*i32 p) {
    *p += 1
}

var i32 x = 10
var *i32 ptr = &x
increment(ptr)        // x is now 11
```

On a pointer to a `type`, field and method access uses `.` directly (no `->`): `ptr.hit(10)`.

### Optionals (`?T` & `?*T`)

A potentially absent value uses `?T` (or `?*T` for a nullable pointer). It holds either a `T` value or `none`. Unwrap it safely with `else`:

```crux
var ?i32 found = none
var i32 value = found else 42    // 42 if none
```

### Exception-Free Error Handling (`!T` + `catch`)

A function that may fail returns `!T`. On failure, it returns `error("message")`; the caller must handle it explicitly with `catch`:

```crux
op !f64 divide(f64 a, f64 b) {
    if (b == 0.0) {
        return error("division by zero")
    }
    return a / b
}

op i32 main(List<String> args) {
    var f64 res = divide(10.0, 0.0) catch err {
        print("Error: {err}\n")
        return 1
    }
    print("Result = {res}\n")
    return 0
}
```

Inside a function that also returns `!U`, you can propagate the error directly with `return err`.

---

## 8. Object-Oriented Programming (`type`, `mixin`, `enum`, `extend`)

### Classes / Structs (`type`)

* **Binary visibility**: private by default (`-` optional), public with `+`.
* **Explicit `self.`**: inside instance methods, all field and method accesses must use `self.`.
* **Constructor**: method with the exact same name as the `type`.
* **`to_s()` convention**: defining `+op String to_s()` makes a `type` usable directly in `print("{obj}")` and string interpolation.
* **Class members (`static`)**: fields or methods attached to the type itself (`Point.DIMENSIONS`, `Point.origin()`).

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

### Compile-Time Introspection

Every `type` (or instance) supports zero-cost compile-time introspection:
* `Point.type_name()` → `"Point"` (`String`)
* `Point.field_count()` → number of instance fields (`u64`)
* `Point.fields()` → field names list (`String`)
* `Point.methods()` → method names list (`String`)

### Single Inheritance (`type B : A`)

A `type` may inherit from one parent:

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

Mixins compose reusable fields and methods at compile time with zero runtime overhead:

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

Two **standard mixins** are built into the compiler:
* `use Equatable`: enables `==` and `!=` on a `type` implementing `+op bool eq(Self other)`.
* `use Comparable`: enables `<`, `<=`, `>`, `>=`, `==`, `!=` on a `type` implementing `+op i32 cmp(Self other)`.

### Enumerations (`enum`)

```crux
enum State { Idle, Running, Dead }

var State s = State.Running
switch (s) {
    case State.Idle { print("Idle\n") }
    case State.Running { print("Running\n") }
    case State.Dead { print("Dead\n") }
}
```

### Extensions (`extend`)

Add methods to any existing `type` or primitive type:

```crux
extend i32 {
    +op bool is_even() {
        return self % 2 == 0
    }
}

var i32 n = 42
if (n.is_even()) {
    print("{n} is even\n")
}
```

---

## 9. Built-in Collections

All collections are generic and available **without any import**:

| Collection | Role | Main Members |
| :--- | :--- | :--- |
| `List<T>` | Dynamic array | `.push(v)`, `.pop() -> ?T`, `.peek() -> ?T`, `.reserve(cap)`, `.clear()`, `.is_empty()`, `.len`, `list[i]` |
| `Dict<K, V>` | Hash table | `.set(k, v)`, `.get(k) -> ?V`, `.has(k) -> bool`, `.remove(k) -> bool`, `.clear()`, `.is_empty()`, `.len` |
| `Set<T>` | Unique set | `.add(v)`, `.has(v) -> bool`, `.remove(v) -> bool`, `.clear()`, `.is_empty()`, `.len` |
| `Stack<T>` | LIFO stack | `.push(v)`, `.pop() -> ?T`, `.peek() -> ?T`, `.clear()`, `.is_empty()`, `.len` |
| `Queue<T>` | FIFO queue | `.push(v)`, `.pop() -> ?T`, `.peek() -> ?T`, `.clear()`, `.is_empty()`, `.len` |

Example:

```crux
var List<i32> nums = List<i32>()
nums.reserve(100)
nums.push(10)
nums.push(20)
print("First = {nums[0]}, len = {nums.len}\n")

var Dict<String, i32> scores = Dict<String, i32>()
scores.set("Alex", 42)
var i32 s = scores.get("Alex") else 0
print("Alex score = {s}\n")
```

---

## 10. Input / Output (`fs` & `input`)

Available without import:

| Function | Signature | Description |
| :--- | :--- | :--- |
| `fs.read(path)` | `(String) -> !String` | Reads an entire file |
| `fs.write(path, content)` | `(String, String) -> !void` | Writes (or overwrites) a file |
| `fs.exists(path)` | `(String) -> bool` | Checks whether a file exists |
| `input()` | `() -> !String` | Reads a line from standard input (`stdin`) |

```crux
fs.write("notes.txt", "Hello Crux\n") catch err {
    print("Write failed: {err}\n")
    return 1
}

if (fs.exists("notes.txt")) {
    var String content = fs.read("notes.txt") catch err {
        print("Read failed: {err}\n")
        return 1
    }
    print("{content}")
}
```

---

## 11. Memory & Arenas (`mem`)

Crux has **no Garbage Collector**:
1. Primitives and local `type` values live on the **stack** by default.
2. For temporary dynamic allocations (`String`, `List`, etc.), a **`mem { ... }`** block opens a dedicated **memory arena**. When the block exits, everything allocated inside is freed at once in **O(1)** (backed by an internal chunk pool to avoid repeated OS allocations).

```crux
for (i32 step in 0..10000) {
    mem {
        var List<i32> tmp = List<i32>()
        for (i32 i in 0..64) {
            tmp.push(i * step)
        }
        var String summary = "step={step} last={tmp[63]}"
        // All memory for tmp and summary is freed instantly here
    }
}
```

> **Best practice:** do not return or store outside a `mem { ... }` block a reference or collection allocated inside it.

---

## 12. Modules (`import`) & Standard Library (`std/`)

### Importing Local Files

```crux
import utils              // Loads ./utils.crx (relative to current file)
import "lib/helpers.crx"  // Explicit relative path
```

Imports are automatically deduplicated (a file imported multiple times is loaded only once).

### Standard Library (`import std/<module>`)

#### `std/math`
Import: `import std/math` — provides `Math`:
* Constants: `Math.PI`, `Math.E`
* Floating-point (`f64`): `Math.abs(x)`, `Math.min(a, b)`, `Math.max(a, b)`, `Math.clamp(x, lo, hi)`, `Math.sqrt(x)`, `Math.pow(base, exp)`, `Math.sin(x)`, `Math.cos(x)`, `Math.floor(x)`, `Math.ceil(x)`
* Integer (`i32`): `Math.abs_i32(x)`, `Math.min_i32(a, b)`, `Math.max_i32(a, b)`, `Math.clamp_i32(x, lo, hi)`

#### `std/time`
Import: `import std/time`:
* Functions: `now_ns() -> i64`, `now_ms() -> i64`, `sleep_ms(i64 ms)`
* `Stopwatch`: `Stopwatch()`, `.reset()`, `.elapsed_ns() -> i64`, `.elapsed_ms() -> i64`

#### `std/random`
Import: `import std/random`:
* `Rng` (xorshift64 PRNG): `Rng(u64 seed = 0)` (clock-seeded if `0`), `.next_u64() -> u64`, `.range(i64 min, i64 max) -> i64` (inclusive), `.next_f64() -> f64` (`[0.0, 1.0)`), `.next_bool() -> bool`

#### `std/os`
Import: `import std/os` — provides `Os`:
* `Os.env(String name) -> ?String`: reads an environment variable
* `Os.cwd() -> String`: returns the current working directory
* `Os.exec(String cmd) -> i32`: runs a shell command and returns its exit code
* `Os.exit(i32 code = 0)`: terminates the process immediately

#### `std/json`
Import: `import std/json` — provides `Json`:
* `Json.is_valid(String src) -> bool`: validates JSON syntax
* `Json.get_string(src, key) -> ?String`, `Json.get_i64(src, key) -> ?i64`, `Json.get_f64(src, key) -> ?f64`, `Json.get_bool(src, key) -> ?bool`
* `Json.get_raw(src, key) -> ?String`: extracts a nested JSON object/array as raw JSON
* `Json.escape(String s) -> String`, `Json.quote(String s) -> String`

#### `std/net`
Import: `import std/net` — provides `TcpListener` and `TcpStream`:
* `TcpListener.bind(String host, i32 port) -> !TcpListener`, `.local_port() -> i32`, `.accept() -> !TcpStream`, `.close()`
* `TcpStream.connect(String host, i32 port) -> !TcpStream`, `.write(String data) -> !i64`, `.read(i64 max_bytes = 4096) -> !String`, `.close()`

#### `std/thread`
Import: `import std/thread` — provides `Thread` and `Mutex` (backed by POSIX `pthread`, each thread gets its own thread-local memory arena):
* `Thread.spawn(op void() fn) -> !Thread`, `.join()`
* `Mutex()`, `.lock()`, `.unlock()`, `.destroy()`

---

## 13. C Interoperability (`extern "C"`)

Crux calls C functions directly with zero boilerplate. Declare their prototypes in an `extern "C" { ... }` block and pass any required linker flags (`-l...`) to `crux build` / `crux run`:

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

Building with an external C library:

```bash
crux run my_app.crx -lm
```

*(Note: `-lm` is linked automatically by `crux`; any other C library such as `-lsqlite3` or `-lSDL2` can be passed the same way.)*

---

## 14. Tooling: Formatter, LSP & `--release` Mode

* **Automatic formatter (`crux fmt file.crx`)**: normalizes indentation and spacing in place. Integrated into VS Code via *Format Document*.
* **Language Server (`crux lsp`)**: powers the VS Code extension (`editors/vscode/`) with live diagnostics (errors & warnings), autocompletion, hover docs, *Go to Definition*, *Outline*, and *Signature Help*.
* **`--release` mode**: enables `-O3 -march=native -flto -DNDEBUG` in the C backend along with codegen optimizations (constant folding, single-buffer string interpolation, `static inline` for small functions).
