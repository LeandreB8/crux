#!/usr/bin/env bash
set -euo pipefail

# Suite de benchmarks : C (gcc -O2) vs Rust (rustc -O) vs Crux vs Python 3
# Usage : ./benchmarks/run_bench.sh [fib|primes|pi]

BENCH_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$BENCH_DIR/.." && pwd)"

TMP_DIR=$(mktemp -d)
cleanup() {
    rm -rf "$TMP_DIR"
    rm -f "$BENCH_DIR/fib" "$BENCH_DIR/primes" "$BENCH_DIR/pi"
}
trap cleanup EXIT

HAS_RUST=0
if command -v rustc >/dev/null 2>&1; then
    HAS_RUST=1
fi

# Mesure le temps d'exécution en millisecondes d'une commande
measure_ms() {
    local start end
    start=$(date +%s%3N)
    "$@" > "$TMP_DIR/out.txt"
    end=$(date +%s%3N)
    echo $((end - start))
}

run_one_bench() {
    local name="$1"
    local title="$2"

    local c_bin="$TMP_DIR/${name}_c"
    local rs_bin="$TMP_DIR/${name}_rs"
    local crx_bin="$BENCH_DIR/${name}"

    echo "============================================================"
    echo " Benchmark : $title"
    echo "============================================================"

    # 1. Compilation préalable (hors mesure d'exécution)
    gcc -std=c11 -O2 "$BENCH_DIR/${name}.c" -o "$c_bin"
    "$ROOT_DIR/crux" build "$BENCH_DIR/${name}.crx" >/dev/null
    if [[ "$HAS_RUST" -eq 1 ]]; then
        rustc -O "$BENCH_DIR/${name}.rs" -o "$rs_bin"
    fi

    # 2. Exécutions mesurées
    local t_c out_c t_crx out_crx t_rs out_rs t_py out_py
    t_c=$(measure_ms "$c_bin")
    out_c=$(cat "$TMP_DIR/out.txt")

    t_crx=$(measure_ms "$crx_bin")
    out_crx=$(cat "$TMP_DIR/out.txt")

    t_rs=0
    out_rs="$out_c"
    if [[ "$HAS_RUST" -eq 1 ]]; then
        t_rs=$(measure_ms "$rs_bin")
        out_rs=$(cat "$TMP_DIR/out.txt")
    fi

    t_py=$(measure_ms python3 "$BENCH_DIR/${name}.py")
    out_py=$(cat "$TMP_DIR/out.txt")

    # 3. Vérifie que tous les langages donnent exactement le même résultat
    if [[ "$out_c" != "$out_crx" || "$out_c" != "$out_py" || "$out_c" != "$out_rs" ]]; then
        echo "ERREUR: résultats différents pour '$name' !"
        echo "  C      : $out_c"
        echo "  Rust   : $out_rs"
        echo "  Crux   : $out_crx"
        echo "  Python : $out_py"
        exit 1
    fi

    echo "Résultat vérifié : $out_crx"
    echo ""
    printf "%-14s | %10s | %s\n" "Langage" "Temps (ms)" "Rapport vs Python"
    printf "%-14s-+-%10s-+-%s\n" "--------------" "----------" "-----------------"

    local ratio_c ratio_crx ratio_rs
    ratio_c=$(awk -v py="$t_py" -v t="$t_c" 'BEGIN { if (t == 0) t = 1; printf "%.1fx plus rapide", py / t }')
    ratio_crx=$(awk -v py="$t_py" -v t="$t_crx" 'BEGIN { if (t == 0) t = 1; printf "%.1fx plus rapide", py / t }')

    printf "%-14s | %7d ms | %s\n" "C (gcc -O2)" "$t_c" "$ratio_c"
    if [[ "$HAS_RUST" -eq 1 ]]; then
        ratio_rs=$(awk -v py="$t_py" -v t="$t_rs" 'BEGIN { if (t == 0) t = 1; printf "%.1fx plus rapide", py / t }')
        printf "%-14s | %7d ms | %s\n" "Rust (-O)"   "$t_rs" "$ratio_rs"
    else
        printf "%-14s | %10s | %s\n"   "Rust (-O)"   "N/A"   "(rustc non installé)"
    fi
    printf "%-14s | %7d ms | %s\n" "Crux"        "$t_crx" "$ratio_crx"
    printf "%-14s | %7d ms | %s\n" "Python 3"    "$t_py" "référence (1.0x)"
    echo ""
}

target="${1:-all}"

if [[ "$target" == "all" || "$target" == "fib" ]]; then
    run_one_bench "fib" "fib(36) récursif (appels de fonctions & récursion)"
fi
if [[ "$target" == "all" || "$target" == "primes" ]]; then
    run_one_bench "primes" "Nombres premiers < 200 000 (boucles, modulo & if)"
fi
if [[ "$target" == "all" || "$target" == "pi" ]]; then
    run_one_bench "pi" "Série de Leibniz 20M termes (calcul flottant f64 & casts)"
fi
