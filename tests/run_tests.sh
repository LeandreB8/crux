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

echo "=== Tous les tests sont passés ==="
