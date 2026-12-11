# Crux Language Specification (Reference)

This document defines the official syntax and semantics of the **Crux** programming language (`.crx`).

---

## 1. Philosophy & Core Rules

1. **One clear way to do each thing** (one `for` loop, one comment style `//`, one visibility system `+`/`-`, one keyword before every declaration).
2. **Strict typing with zero implicit conversions**: no silent coercions (e.g. `i32 + f64` is a compile-time error). Explicit casts use the target type name: `f64(x)`.
3. **Null-Safety**: no value or pointer can be `null` by default. Potentially absent values use `?Type` and must be unwrapped before use.
4. **Zero exceptions**: functions that can fail return `!Type` and are handled explicitly with `catch`.
5. **Binary visibility**: private by default (`-` optional), public with `+`.
6. **Batteries included**: `String`, `List<T>`, `Dict<K, V>`, `Set<T>`, `Stack<T>`, `Queue<T>`, `print`, and basic I/O (`fs`, `input`) are available without import.

---

## 2. Lexical Syntax

* **File extension**: `.crx` (UTF-8).
* **Statement terminator**: newline (no mandatory `;`).
* **Blocks**: delimited by `{ ... }`.
* **Comments**: single-line only with `//`.
* **Reserved keywords**:
  `var`, `const`, `op`, `type`, `mixin`, `enum`, `extend`, `use`, `import`, `extern`, `mem`, `static`,
  `if`, `else`, `for`, `in`, `switch`, `case`, `default`, `break`, `continue`, `return`,
  `catch`, `self`, `none`, `true`, `false`, `void`.

---

## 3. Types

### 3.1 Primitive Types (Explicit Sizes)

| Category | Types |
| :--- | :--- |
| Signed integers | `i8`, `i16`, `i32`, `i64` |
| Unsigned integers | `u8`, `u16`, `u32`, `u64` |
| Floating point | `f32`, `f64` |
| Other | `bool`, `char`, `void` (function return only) |

### 3.2 Prefix Type Modifiers

Modifiers are attached to the type and read **left-to-right**:

* `*T`: **non-null** pointer to `T`. Address via `&x`, dereference via `*ptr` (direct field/method access via `ptr.field`).
* `?T`: optional — holds a value of type `T` or `none`.
* `?*T`: nullable pointer (`none`, transpiles directly to `T*` with compile-time null checks).
* `!T`: fallible result (`op` return type only) — holds a value of type `T` or an error.

### 3.3 Built-in Types

* `String`: safe UTF-8 string represented in C as `{ const char* data; uint64_t len; }` with a hidden trailing `\0` (O(1) length + zero-copy C FFI via `.cstr`).
* `List<T>`: typed dynamic array.
* `Dict<K, V>`: generic key → value hash table.
* `Set<T>`: generic set of unique values.
* `Stack<T>`: typed LIFO stack.
* `Queue<T>`: typed FIFO queue.

### 3.4 Explicit Casts

```crux
var i32 a = 5
var f64 b = f64(a) + 2.5
```

---

## 4. Variables & Constants

Every declaration starts with `var` (mutable) or `const` (immutable), followed by the type, then the name:

```crux
const f64 PI = 3.14159
var i32 count = 0
var *i32 ptr = &count
var ?i32 maybe = none
```

---

## 5. Functions & Methods (`op`)

Every function or method starts with `op`, followed by return type, name, and parameters:

```crux
op i32 add(i32 a, i32 b) {
    return a + b
}

op void say_hi(String name = "world") {
    print("Hello {name}!\n")
}
```

Parameters may have **default values** (on functions, methods, extensions, and constructors); all defaulted parameters must appear at the end of the parameter list.

### Entry Point `main`

```crux
op i32 main(List<String> args) {
    // args.len == argc, args[i] == argv[i]
    return 0
}
```

### Function Types, Lambdas & Generics

* **Function type**: `op ReturnType(ParamType1, ParamType2)` (e.g. `op bool(i32)`).
* **Lambda**: `op ReturnType(Type1 p1, ...) { ... }`. Top-level `op` functions can also be passed by name.
* **User-defined generics**: `type Box<T> { ... }`, `op T max_val<T>(T a, T b) { ... }`, instantiated via monomorphization (`Box<i32>(42)`, `max_val<f64>(3.5, 1.2)`).

---

## 6. Control Flow

Conditions for `if`, `for`, and `switch` are **always parenthesized**. `else` goes on a new line after `}`.

### 6.1 Conditionals (`if` / `else` and `switch`)

```crux
if (x > 0) {
    print("positive\n")
}
else {
    print("zero or negative\n")
}

switch (state) {
    case State.Idle { print("idle\n") }
    case State.Running { print("running\n") }
    default { print("other\n") }
}
```

### 6.2 Single Loop (`for`)

Four forms, all using `for (...)`:

```crux
for (i32 i in 0..10) { ... }        // Range (0 inclusive to 10 exclusive)
for (String arg in args) { ... }    // Collection iteration
for (count < 5) { count += 1 }      // Conditional loop (while equivalent)
for () { break }                    // Infinite loop
```

`break` and `continue` are supported.

---

## 7. Null-Safety & Error Handling

### 7.1 Optionals (`?T`)

```crux
var ?i32 maybe = none
var i32 value = maybe else 42       // Fallback value if none
```

### 7.2 Errors (`!T` + `catch`)

```crux
op !String load_file(String path) {
    var String data = fs.read(path) catch err {
        return err
    }
    return data
}
```

---

## 8. OOP: `type`, `mixin`, `enum`, and `extend`

* **Visibility**:
  * `-` or omitted = private (accessible only inside methods of the `type`).
  * `+` = public (read/write for `+var`, read-only for `+const`, externally callable for `+op`).
* **Mandatory `self.`**: inside instance methods, all accesses to fields or methods must use `self.`.
* **Constructor**: method sharing the exact name of the `type`.
* **`to_s()` convention**: defining `+op String to_s()` makes a `type` printable and interpolable in `{...}`.
* **Single inheritance**: `type Child : Parent { ... }` (at most 1 parent).
* **Mixins**: declared with `mixin Name { ... }` and included via `use Name`.
* **Extensions**: `extend Type { ... }` adds methods to an existing `type` or primitive (`extend i32 { ... }`).

---

## 9. Output (`print`) & Interpolation

`print` does **not** append a newline automatically (`\n` is explicit). Expressions inside `{...}` in a string literal are interpolated and type-checked at compile time:

```crux
print("Player {p.name}: {p.get_hp()} HP\n")
```

---

## 10. Memory (`mem`), Modules (`import`) & C FFI (`extern "C"`)

* **Stack** by default for primitives and value structs.
* **Memory arenas (`mem`)**: dynamic allocations inside `mem { ... }` are freed in O(1) upon leaving the block.
* **Modules (`import`)**:
  * `import "file.crx"` or `import name` (relative to the current file)
  * `import std/<module>` (resolved from `$CRUX_STD_PATH`, `<crux_dir>/std/`, or `./std/`)
* **C interoperability**:

```crux
extern "C" {
    op i32 puts(*u8 s)
}
```
