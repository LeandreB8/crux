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
tmp_bad=$(mktemp --suffix=.crx)
trap 'rm -f "$tmp_bad"' EXIT

cat > "$tmp_bad" << 'EOF'
op i32 main(List<String> args) {
    var i32 a = 5
    var f64 b = 2.5
    var f64 c = a + b
    return 0
}
EOF
if ./crux check "$tmp_bad" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter i32 + f64"
    exit 1
fi
echo "PASS: sema rejette i32 + f64 (typage strict)"

# 7. Type Checker (Sema) : doit rejeter la modification d'une const
cat > "$tmp_bad" << 'EOF'
op i32 main(List<String> args) {
    const i32 x = 10
    x = 20
    return 0
}
EOF
if ./crux check "$tmp_bad" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter la modification d'une const"
    exit 1
fi
echo "PASS: sema rejette la modification d'une const"

# 8. Type Checker (Sema) : doit accepter le cast explicite f64(a) + b
cat > "$tmp_bad" << 'EOF'
op i32 main(List<String> args) {
    var i32 a = 5
    var f64 b = 2.5
    var f64 c = f64(a) + b
    print("c = {c}\n")
    return 0
}
EOF
./crux check "$tmp_bad" | grep -q "OK"
echo "PASS: sema accepte le cast explicite f64(a) + b"

echo "=== Tous les tests sont passés ==="
