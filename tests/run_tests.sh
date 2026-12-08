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

echo "=== Tous les tests sont passés ==="
