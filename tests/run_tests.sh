#!/usr/bin/env bash
set -euo pipefail

echo "=== Tests Crux ==="

# Vérifie que le binaire ./crux répond bien à --version
out=$(./crux --version)
if [[ "$out" != crux* ]]; then
    echo "FAIL: sortie inattendue pour --version : $out"
    exit 1
fi
echo "PASS: crux --version ($out)"

echo "=== Tous les tests sont passés ==="
