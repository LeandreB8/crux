#!/usr/bin/env bash
set -euo pipefail

echo "=== Tests Crux ==="

# 1. Version
out=$(./crux --version)
if [[ "$out" != crux* ]]; then
    echo "FAIL: sortie inattendue pour --version : $out"
    exit 1
fi
echo "PASS: crux --version ($out)"

# 2. Lexer sur examples/hello.crx
lex_hello=$(./crux lex examples/hello.crx)
echo "$lex_hello" | grep -q "OP           op"
echo "$lex_hello" | grep -q "I32          i32"
echo "$lex_hello" | grep -q "CONST        const"
echo "$lex_hello" | grep -q "VAR          var"
echo "$lex_hello" | grep -q "EQ_EQ        =="
echo "$lex_hello" | grep -q "ELSE         else"
echo "$lex_hello" | grep -q "EOF"
echo "PASS: crux lex examples/hello.crx"

# 3. Lexer sur examples/overview.crx
lex_overview=$(./crux lex examples/overview.crx)
echo "$lex_overview" | grep -q "MIXIN        mixin"
echo "$lex_overview" | grep -q "TYPE         type"
echo "$lex_overview" | grep -q "EXTEND       extend"
echo "$lex_overview" | grep -q "DOT_DOT      \.\."
echo "$lex_overview" | grep -q "QUESTION     ?"
echo "$lex_overview" | grep -q "BANG         !"
echo "$lex_overview" | grep -q "MEM          mem"
echo "$lex_overview" | grep -q "FLOAT_LIT    2.0"
echo "PASS: crux lex examples/overview.crx"

# 4. Parser sur examples/hello.crx
ast_hello=$(./crux parse examples/hello.crx)
echo "$ast_hello" | grep -q "Program (2 ops)"
echo "$ast_hello" | grep -q "OpDecl i32 add(i32 a, i32 b)"
echo "$ast_hello" | grep -q "OpDecl i32 main(List<String> args)"
echo "$ast_hello" | grep -q "ConstDecl i32 x"
echo "$ast_hello" | grep -q "VarDecl i32 res"
echo "$ast_hello" | grep -q "If"
echo "$ast_hello" | grep -q "Else:"
echo "PASS: crux parse examples/hello.crx"

# 5. Type Checker (Sema) : programme valide
./crux check examples/hello.crx | grep -q "OK"
echo "PASS: crux check examples/hello.crx"

# 6. Type Checker (Sema) : doit rejeter i32 + f64 (Règle 2 : zéro conversion implicite)
tmp_file=$(mktemp --suffix=.crx)
trap 'rm -f "$tmp_file"' EXIT

cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var i32 a = 5
    var f64 b = 2.5
    var f64 c = a + b
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter i32 + f64"
    exit 1
fi
echo "PASS: sema rejette i32 + f64 (typage strict)"

# 7. Type Checker (Sema) : doit rejeter la modification d'une const
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    const i32 x = 10
    x = 20
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter la modification d'une const"
    exit 1
fi
echo "PASS: sema rejette la modification d'une const"

# 8. End-to-end : crux run examples/hello.crx
run_hello=$(./crux run examples/hello.crx)
if [[ "$run_hello" != "Bonjour depuis Crux ! Resultat = 42" ]]; then
    echo "FAIL: sortie inattendue pour hello.crx : '$run_hello'"
    exit 1
fi
echo "PASS: crux run examples/hello.crx -> '$run_hello'"

# 9. End-to-end : boucle for (plage), cast explicite f64(x), fonction définie après main
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var i32 total = 0
    for (i32 i in 1..6) {
        total += double_val(i)
    }
    var f64 half = f64(total) / 2.0
    print("total={total} half={half}\n")
    return 0
}

op i32 double_val(i32 n) {
    return n * 2
}
EOF
run_loop=$(./crux run "$tmp_file")
if [[ "$run_loop" != "total=30 half=15" ]]; then
    echo "FAIL: sortie inattendue pour boucle+cast : '$run_loop'"
    exit 1
fi
echo "PASS: crux run (for 1..6, cast f64, ordre libre des op) -> '$run_loop'"

# 10. Phase 2.1 : Pointeurs explicites (*T, &x, *ptr = val, swap par pointeur)
cat > "$tmp_file" << 'EOF'
op void swap(*i32 a, *i32 b) {
    var i32 tmp = *a
    *a = *b
    *b = tmp
}

op i32 main(List<String> args) {
    var i32 x = 10
    var i32 y = 42
    swap(&x, &y)
    var *i32 ptr = &x
    *ptr += 1
    print("x={x} y={y}\n")
    return 0
}
EOF
run_ptr=$(./crux run "$tmp_file")
if [[ "$run_ptr" != "x=43 y=10" ]]; then
    echo "FAIL: sortie inattendue pour les pointeurs : '$run_ptr'"
    exit 1
fi
echo "PASS: crux run pointeurs (*T, &x, *ptr = val, swap) -> '$run_ptr'"

# 11. Phase 2.1 : doit rejeter &x sur une constante const
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    const i32 c = 5
    var *i32 p = &c
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter &c sur une const"
    exit 1
fi
echo "PASS: sema rejette &c sur une const"

# 12. Phase 2.1 : doit rejeter un pointeur *T non initialisé (garanti non-nul)
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var *i32 p
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter un pointeur *T non initialisé"
    exit 1
fi
echo "PASS: sema rejette un pointeur *T non initialisé"

# 13. Phase 2.2 : Null-Safety (?T, ?*T, none, else) end-to-end
cat > "$tmp_file" << 'EOF'
op ?i32 safe_div(i32 a, i32 b) {
    if (b == 0) {
        return none
    }
    return a / b
}

op i32 main(List<String> args) {
    var ?i32 a = safe_div(20, 4)
    var ?i32 b = safe_div(20, 0)
    var i32 r1 = a else -1
    var i32 r2 = b else 99

    var i32 fallback = 7
    var ?*i32 maybe_ptr = none
    var *i32 safe_ptr = maybe_ptr else &fallback
    var i32 r3 = *safe_ptr

    print("r1={r1} r2={r2} r3={r3}\n")
    return 0
}
EOF
run_opt=$(./crux run "$tmp_file")
if [[ "$run_opt" != "r1=5 r2=99 r3=7" ]]; then
    echo "FAIL: sortie inattendue pour Null-Safety : '$run_opt'"
    exit 1
fi
echo "PASS: crux run Null-Safety (?i32, ?*i32, none, else) -> '$run_opt'"

# 14. Phase 2.2 : doit rejeter `var i32 x = none`
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var i32 x = none
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter var i32 x = none"
    exit 1
fi
echo "PASS: sema rejette var i32 x = none"

# 15. Phase 2.2 : doit rejeter l'usage direct d'un ?i32 sans `else`
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var ?i32 x = 5
    var i32 y = x + 1
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter x + 1 sur ?i32"
    exit 1
fi
echo "PASS: sema rejette l'usage direct d'un ?i32 sans else"

# 16. Phase 2.2 : doit rejeter le déréférencement direct d'un ?*i32 sans `else`
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var ?*i32 p = none
    var i32 v = *p
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter *p sur ?*i32"
    exit 1
fi
echo "PASS: sema rejette *p sur ?*i32 sans else"

# 17. Phase 2.3 : Gestion d'erreurs (!T, error(), catch, propagation) end-to-end
cat > "$tmp_file" << 'EOF'
op !i32 divide(i32 a, i32 b) {
    if (b == 0) {
        return error("division par zero")
    }
    return a / b
}

op !i32 double_div(i32 a, i32 b) {
    var i32 q = divide(a, b) catch err {
        return err
    }
    return q * 2
}

op i32 main(List<String> args) {
    var i32 ok = double_div(20, 4) catch err {
        print("KO: {err}\n")
        return 1
    }
    var i32 bad = double_div(20, 0) catch err {
        print("ok={ok} err={err}\n")
        return 0
    }
    print("unreachable {bad}\n")
    return 1
}
EOF
run_err=$(./crux run "$tmp_file")
if [[ "$run_err" != "ok=10 err=division par zero" ]]; then
    echo "FAIL: sortie inattendue pour !T/catch : '$run_err'"
    exit 1
fi
echo "PASS: crux run gestion d'erreurs (!i32, error(), catch, propagation) -> '$run_err'"

# 18. Phase 2.3 : doit rejeter un appel !i32 sans catch
cat > "$tmp_file" << 'EOF'
op !i32 divide(i32 a, i32 b) {
    return a / b
}
op i32 main(List<String> args) {
    var i32 x = divide(10, 2)
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter un appel !i32 sans catch"
    exit 1
fi
echo "PASS: sema rejette un appel !i32 sans catch"

# 19. Phase 2.4 : enum + switch (exhaustif, default, entiers, ?Enum, !Enum) end-to-end
cat > "$tmp_file" << 'EOF'
op String describe(State s) {
    switch (s) {
        case State.Idle { return "idle" }
        case State.Running { return "run" }
        case State.Dead { return "dead" }
    }
    return "?"
}

op !State parse_code(i32 code) {
    switch (code) {
        case 0 { return State.Idle }
        case 1 { return State.Running }
        default { return error("code inconnu") }
    }
    return State.Dead
}

enum State {
    Idle,
    Running,
    Dead,
}

op i32 main(List<String> args) {
    var ?State maybe = none
    var State s1 = maybe else State.Idle
    var State s2 = parse_code(1) catch err {
        print("KO {err}\n")
        return 1
    }
    var bool same = s1 == s2
    var String d1 = describe(s1)
    var String d2 = describe(s2)
    print("{d1}-{d2}-{same}\n")
    return 0
}
EOF
run_enum=$(./crux run "$tmp_file")
if [[ "$run_enum" != "idle-run-false" ]]; then
    echo "FAIL: sortie inattendue pour enum+switch : '$run_enum'"
    exit 1
fi
echo "PASS: crux run enum + switch (exhaustif, int, ?Enum, !Enum) -> '$run_enum'"

# 20. Phase 2.4 : switch non exhaustif sur un enum sans default doit être rejeté
cat > "$tmp_file" << 'EOF'
enum State { Idle, Running, Dead }
op i32 main(List<String> args) {
    var State s = State.Idle
    switch (s) {
        case State.Idle { print("ok\n") }
        case State.Running { print("ok\n") }
    }
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter un switch non exhaustif sur enum"
    exit 1
fi
echo "PASS: sema rejette un switch non exhaustif sur enum"

# 21. Phase 2.4 : deux enums distincts sont incompatibles
cat > "$tmp_file" << 'EOF'
enum A { X }
enum B { X }
op i32 main(List<String> args) {
    var A a = A.X
    var B b = B.X
    if (a == b) {
        print("KO\n")
    }
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter A == B entre deux enums distincts"
    exit 1
fi
echo "PASS: sema rejette la comparaison entre deux enums distincts"

# 22. Phase 2.4 : case en double dans un switch doit être rejeté
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var i32 n = 1
    switch (n) {
        case 1 { print("a\n") }
        case 1 { print("b\n") }
        default { print("c\n") }
    }
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter un case en double"
    exit 1
fi
echo "PASS: sema rejette un case en double dans switch"

echo "=== Tous les tests sont passés ==="
