#!/usr/bin/env python3
"""
Suite de benchmarks multi-langages pour Crux.

Usage :
  python3 benchmarks/run_benchmarks.py --list
  python3 benchmarks/run_benchmarks.py --low-level --runs 5 --out docs/benchmarks.md
  python3 benchmarks/run_benchmarks.py crux c cpp rust zc --baseline c
  python3 benchmarks/run_benchmarks.py --all --bench sieve fib --runs 5 --markdown
"""

import argparse
import os
import pathlib
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC_DIR = ROOT / "benchmarks" / "src"

LOW_LEVEL_LANGS = ("c", "crux", "zc", "cpp", "rust", "go")
DISPLAY_ORDER = ("c", "crux", "zc", "cpp", "rust", "go", "java", "js", "python", "lua", "ruby")

BENCHMARKS = [
    (
        "sieve",
        "Crible d'Ératosthène (N = 1 000 000)",
        "Trouve et compte tous les nombres premiers jusqu'à 1 000 000 dans un tableau d'octets. Mesure la vitesse des boucles serrées et des accès mémoire séquentiels/aléatoires.",
        "78498",
    ),
    (
        "fib",
        "Fibonacci récursif — fib(38)",
        "Calcule le 38e nombre de Fibonacci par récursion naïve (des dizaines de millions d'appels). Mesure le coût brut des appels de fonctions et de la pile.",
        "39088169",
    ),
    (
        "particles",
        "Simulation physique POO (5 000 particules × 100 pas)",
        "Met à jour la position et la vitesse de 5 000 objets Particle sur 100 étapes avec gravité et rebonds en virgule flottante f64. Mesure le coût des méthodes POO et du calcul flottant.",
        "3751856",
    ),
    (
        "hashmap",
        "Table de hachage (150 000 insertions + 150 000 recherches)",
        "Insère 150 000 paires clé/valeur (générées par un LCG déterministe) dans une table de hachage puis effectue 150 000 lookups. Mesure l'efficacité du hachage et de la mémoire dynamique.",
        "15254023125",
    ),
    (
        "strings",
        "Traitement de chaînes & parsing (50 000 lignes)",
        "Exécute 50 000 fois un pipeline trim() + split(',') + conversion texte vers entier sur une ligne CSV puis somme les valeurs. Mesure la performance des chaînes et du parsing.",
        "13500000",
    ),
    (
        "arenas",
        "Allocations temporaires intensives (30 000 itérations)",
        "Alloue 30 000 fois un tableau temporaire de 64 entiers et une chaîne formatée puis libère tout à la fin de chaque itération. Mesure la vitesse de l'allocateur (arènes mem {} vs tas/GC).",
        "902467979",
    ),
]


def find_zc_bin(explicit: str | None) -> str | None:
    if explicit and os.path.isfile(explicit) and os.access(explicit, os.X_OK):
        return explicit
    env_bin = os.environ.get("ZC_BIN")
    if env_bin and os.path.isfile(env_bin) and os.access(env_bin, os.X_OK):
        return env_bin
    sibling = ROOT.parent / "charles" / "zc" / "bin" / "zclang"
    if sibling.is_file() and os.access(sibling, os.X_OK):
        return str(sibling)
    found = shutil.which("zclang")
    return found


def first_line(cmd: list[str]) -> str:
    try:
        out = subprocess.check_output(cmd, stderr=subprocess.STDOUT, text=True, timeout=5)
        for line in out.splitlines():
            line = line.strip()
            if line:
                return line
    except Exception:
        pass
    return ""


def detect_languages(zc_override: str | None) -> dict[str, dict]:
    crux_bin = ROOT / "crux"
    zc_bin = find_zc_bin(zc_override)

    langs = {
        "crux": {
            "label": "Crux (--release)",
            "ext": "crx",
            "available": crux_bin.is_file() and os.access(crux_bin, os.X_OK),
            "version": first_line([str(crux_bin), "--version"]) if crux_bin.is_file() else "",
            "bin": str(crux_bin),
            "optional": False,
        },
        "c": {
            "label": "C (gcc -O3)",
            "ext": "c",
            "available": shutil.which("gcc") is not None,
            "version": first_line(["gcc", "--version"]) if shutil.which("gcc") else "",
            "optional": False,
        },
        "cpp": {
            "label": "C++ (g++ -O3)",
            "ext": "cpp",
            "available": shutil.which("g++") is not None,
            "version": first_line(["g++", "--version"]) if shutil.which("g++") else "",
            "optional": False,
        },
        "rust": {
            "label": "Rust (rustc -O3)",
            "ext": "rs",
            "available": shutil.which("rustc") is not None,
            "version": first_line(["rustc", "--version"]) if shutil.which("rustc") else "",
            "optional": False,
        },
        "zc": {
            "label": "ZC (--opt O3 --flto)",
            "ext": "zc",
            "available": zc_bin is not None,
            "version": first_line([zc_bin, "--version"]) if zc_bin else "",
            "bin": zc_bin or "",
            "optional": True,
        },
        "go": {
            "label": "Go",
            "ext": "go",
            "available": shutil.which("go") is not None,
            "version": first_line(["go", "version"]) if shutil.which("go") else "",
            "optional": True,
        },
        "java": {
            "label": "Java (JVM)",
            "ext": "java",
            "available": shutil.which("javac") is not None and shutil.which("java") is not None,
            "version": first_line(["java", "-version"]) if shutil.which("java") else "",
            "optional": False,
        },
        "js": {
            "label": "JavaScript (Node.js)",
            "ext": "js",
            "available": shutil.which("node") is not None,
            "version": first_line(["node", "--version"]) if shutil.which("node") else "",
            "optional": False,
        },
        "python": {
            "label": "Python 3",
            "ext": "py",
            "available": shutil.which("python3") is not None,
            "version": first_line(["python3", "--version"]) if shutil.which("python3") else "",
            "optional": False,
        },
        "lua": {
            "label": "Lua",
            "ext": "lua",
            "available": shutil.which("lua") is not None,
            "version": first_line(["lua", "-v"]) if shutil.which("lua") else "",
            "optional": True,
        },
        "ruby": {
            "label": "Ruby",
            "ext": "rb",
            "available": shutil.which("ruby") is not None,
            "version": first_line(["ruby", "--version"]) if shutil.which("ruby") else "",
            "optional": True,
        },
    }
    return langs


def print_catalog(langs: dict[str, dict]) -> None:
    print("=== Langages supportés ===")
    for key, info in langs.items():
        status = "DISPONIBLE" if info["available"] else ("absent (optionnel)" if info["optional"] else "absent")
        ver = f"  [{info['version']}]" if info["version"] else ""
        print(f"  {key:<8} {info['label']:<22} {status:<20}{ver}")
    print("\n=== Benchmarks disponibles ===")
    for bkey, title, _, expected in BENCHMARKS:
        print(f"  {bkey:<10} {title} (attendu: {expected})")
    avail_ll = " ".join(k for k in LOW_LEVEL_LANGS if langs[k]["available"])
    print("\nExemples d'utilisation :")
    print(f"  python3 benchmarks/run_benchmarks.py --low-level --out docs/benchmarks.md   ({avail_ll})")
    print("  python3 benchmarks/run_benchmarks.py crux c cpp rust zc --baseline c")
    print("  python3 benchmarks/run_benchmarks.py --all --runs 5 --markdown")


def compile_bench(lang: str, info: dict, bench: str, build_dir: pathlib.Path) -> list[str] | None:
    src = SRC_DIR / f"{bench}.{info['ext']}"
    if not src.is_file():
        return None
    out_bin = build_dir / f"{bench}_{lang}"
    if lang == "crux":
        # Copie dans build_dir pour ne pas laisser de binaire dans benchmarks/src/
        tmp_src = build_dir / f"{bench}.crx"
        shutil.copy2(src, tmp_src)
        subprocess.run([info["bin"], "build", "--release", str(tmp_src)],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        return [str(build_dir / bench)]
    if lang == "c":
        subprocess.run(["gcc", "-std=c11", "-O3", "-march=native", "-flto",
                        str(src), "-o", str(out_bin), "-lm"],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        return [str(out_bin)]
    if lang == "cpp":
        subprocess.run(["g++", "-std=c++20", "-O3", "-march=native", "-flto",
                        str(src), "-o", str(out_bin)],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        return [str(out_bin)]
    if lang == "rust":
        subprocess.run(["rustc", "-C", "opt-level=3", "-C", "target-cpu=native",
                        str(src), "-o", str(out_bin)],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        return [str(out_bin)]
    if lang == "zc":
        subprocess.run([info["bin"], "--opt", "O3", "--flto", "--march", "native",
                        "-o", str(out_bin), str(src)],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        return [str(out_bin)]
    if lang == "go":
        subprocess.run(["go", "build", "-o", str(out_bin), str(src)],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        return [str(out_bin)]
    if lang == "java":
        jdir = build_dir / f"java_{bench}"
        jdir.mkdir(exist_ok=True)
        subprocess.run(["javac", "-d", str(jdir), str(src)],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        return ["java", "-cp", str(jdir), bench]
    if lang == "js":
        return ["node", str(src)]
    if lang == "python":
        return ["python3", str(src)]
    if lang == "lua":
        return ["lua", str(src)]
    if lang == "ruby":
        return ["ruby", str(src)]
    return None


def build_rss_helper(build_dir: pathlib.Path) -> str | None:
    """Compile un micro-wrapper C (empreinte ~1.5 Mo) pour mesurer le vrai ru_maxrss sans hériter du RSS de Python."""
    if shutil.which("gcc") is None:
        return None
    src = build_dir / "crx_measure.c"
    exe = build_dir / "crx_measure"
    src.write_text(
        "#define _GNU_SOURCE\n"
        "#include <stdio.h>\n"
        "#include <stdlib.h>\n"
        "#include <sys/resource.h>\n"
        "#include <sys/wait.h>\n"
        "#include <time.h>\n"
        "#include <unistd.h>\n"
        "int main(int argc, char **argv) {\n"
        "    if (argc < 2) return 2;\n"
        "    struct timespec t0, t1;\n"
        "    clock_gettime(CLOCK_MONOTONIC, &t0);\n"
        "    pid_t pid = fork();\n"
        "    if (pid == 0) { execvp(argv[1], argv + 1); _exit(127); }\n"
        "    int st = 0; struct rusage ru;\n"
        "    if (wait4(pid, &st, 0, &ru) < 0) return 3;\n"
        "    clock_gettime(CLOCK_MONOTONIC, &t1);\n"
        "    double ms = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;\n"
        "    fprintf(stderr, \"CRX_BENCH %.4f %ld\\n\", ms, ru.ru_maxrss);\n"
        "    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;\n"
        "}\n",
        encoding="utf-8",
    )
    subprocess.run(["gcc", "-O2", str(src), "-o", str(exe)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return str(exe)


def run_once_measured(cmd: list[str], helper: str | None) -> tuple[float, int, str]:
    """Exécute `cmd` et retourne (elapsed_ms, max_rss_kb, stdout_last_token)."""
    if helper is not None:
        proc = subprocess.run([helper, *cmd], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if proc.returncode != 0:
            raise RuntimeError(proc.stderr.decode("utf-8", errors="replace").strip())
        elapsed_ms = 0.0
        max_rss = 0
        for line in proc.stderr.decode("utf-8", errors="replace").splitlines():
            if line.startswith("CRX_BENCH "):
                parts = line.split()
                elapsed_ms = float(parts[1])
                max_rss = int(parts[2])
        text = proc.stdout.decode("utf-8", errors="replace").strip()
    else:
        t0 = time.perf_counter()
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        _, status, rusage = os.wait4(proc.pid, 0)
        elapsed_ms = (time.perf_counter() - t0) * 1000.0
        out_bytes = proc.stdout.read() if proc.stdout else b""
        err_bytes = proc.stderr.read() if proc.stderr else b""
        if proc.stdout:
            proc.stdout.close()
        if proc.stderr:
            proc.stderr.close()
        if not os.WIFEXITED(status) or os.WEXITSTATUS(status) != 0:
            raise RuntimeError(err_bytes.decode("utf-8", errors="replace").strip())
        max_rss = int(rusage.ru_maxrss)
        text = out_bytes.decode("utf-8", errors="replace").strip()
    # Accepte "78498" ou "res: 78498" (sortie std/io de ZC)
    token = text.splitlines()[-1].strip() if text else ""
    if ":" in token:
        token = token.split(":")[-1].strip()
    return elapsed_ms, max_rss, token


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Suite de benchmarks multi-langages pour Crux (CPU + pic mémoire RSS)."
    )
    parser.add_argument("languages", nargs="*", help="Langages à comparer (ex: crux c cpp rust zc)")
    parser.add_argument("--list", action="store_true", help="Afficher les langages disponibles et quitter")
    parser.add_argument("--low-level", action="store_true", help="Sélectionner tous les langages bas niveau compilés disponibles (crux, c, cpp, rust, zc, go)")
    parser.add_argument("--all", action="store_true", help="Exécuter sur tous les langages disponibles (low-level + high-level)")
    parser.add_argument("--baseline", default="c", help="Langage de référence pour le ratio relatif (défaut: c)")
    parser.add_argument("--bench", nargs="+", help="Filtrer les benchmarks à exécuter")
    parser.add_argument("--runs", type=int, default=20, help="Nombre d'exécutions par benchmark (défaut: 20)")
    parser.add_argument("--zc-bin", default=None, help="Chemin vers l'exécutable zclang (optionnel)")
    parser.add_argument("--markdown", action="store_true", help="Afficher les tableaux triés en Markdown")
    parser.add_argument("-o", "--out", default=None, help="Écrire le rapport Markdown complet dans ce fichier")
    args = parser.parse_args()

    langs = detect_languages(args.zc_bin)

    if args.list or (not args.all and not args.low_level and not args.languages):
        print_catalog(langs)
        return 0

    if args.low_level:
        selected = [k for k in LOW_LEVEL_LANGS if langs[k]["available"]]
    elif args.all:
        selected = [k for k, v in langs.items() if v["available"]]
    else:
        selected = []
        for lang in args.languages:
            if lang not in langs:
                print(f"Erreur: langage inconnu '{lang}'. Lancez avec --list.", file=sys.stderr)
                return 1
            if not langs[lang]["available"]:
                print(f"Ignoré: '{lang}' n'est pas installé sur cette machine.", file=sys.stderr)
                continue
            if lang not in selected:
                selected.append(lang)

    if not selected:
        print("Aucun langage disponible sélectionné.", file=sys.stderr)
        return 1

    benches = BENCHMARKS
    if args.bench:
        wanted = set(args.bench)
        benches = [b for b in BENCHMARKS if b[0] in wanted]
        if not benches:
            print("Aucun benchmark correspondant.", file=sys.stderr)
            return 1

    # Ordonne les langages sélectionnés selon DISPLAY_ORDER (crux, zc, c, cpp, rust, ...)
    selected.sort(key=lambda l: DISPLAY_ORDER.index(l) if l in DISPLAY_ORDER else 999)

    baseline_lang = args.baseline if args.baseline in selected else None
    ref_label = f"vs {baseline_lang.upper()}" if baseline_lang else "Relatif"
    print(f"Langages sélectionnés : {', '.join(selected)} ({args.runs} runs/benchmark, temps médian, RSS moyen, ref: {ref_label})\n")

    # results[bench][lang] = (median_ms, median_rss_kb) ou None si échec
    results: dict[str, dict[str, tuple[float, int] | None]] = {}

    with tempfile.TemporaryDirectory(prefix="crux_bench_") as tmp:
        build_dir = pathlib.Path(tmp)
        helper = build_rss_helper(build_dir)
        for bkey, title, explanation, expected in benches:
            results[bkey] = {}
            print(f"--- {bkey}: {title} ---")
            print(f"  {explanation}")
            for lang in selected:
                try:
                    cmd = compile_bench(lang, langs[lang], bkey, build_dir)
                    if cmd is None:
                        results[bkey][lang] = None
                        continue
                    times = []
                    rss_vals = []
                    for _ in range(args.runs):
                        ms, rss, got = run_once_measured(cmd, helper)
                        if got != expected:
                            raise RuntimeError(f"sortie invalide: attendu {expected}, obtenu {got}")
                        times.append(ms)
                        rss_vals.append(rss)
                    med_ms = statistics.median(times)
                    avg_rss = int(round(statistics.mean(rss_vals)))
                    results[bkey][lang] = (med_ms, avg_rss)
                except Exception as exc:
                    results[bkey][lang] = None
                    print(f"  {lang:<8} ERREUR ({exc})")
            # Affiche les résultats dans l'ordre fixe (c, crux, zc, ...) avec marqueur sur les meilleurs
            valid = [(l, r) for l, r in results[bkey].items() if r is not None]
            best_ms = min((r[0] for _, r in valid), default=1.0)
            best_rss = min((r[1] for _, r in valid), default=1)
            base_entry = results[bkey].get(baseline_lang) if baseline_lang else None
            ref_ms = base_entry[0] if base_entry is not None else best_ms
            ref_rss = base_entry[1] if base_entry is not None else best_rss
            for l in selected:
                r = results[bkey].get(l)
                if r is None:
                    continue
                ms, rss = r
                t_ratio = ms / ref_ms if ref_ms > 0 else 1.0
                r_ratio = rss / ref_rss if ref_rss > 0 else 1.0
                t_mark = "*" if ms == best_ms else " "
                r_mark = "*" if rss == best_rss else " "
                print(f"  {l:<8} {t_mark}{ms:8.2f} ms ({t_ratio:5.2f}x)  |  RSS moy: {r_mark}{rss:6d} Ko ({r_ratio:5.2f}x)")
            print()

    if args.markdown or args.out:
        md_lines: list[str] = []
        md_lines.append("# Benchmarks Crux\n")
        ref_note = (
            f"Les ratios (**Ratio temps** et **Ratio RSS**) prennent **{langs[baseline_lang]['label']}** comme référence fixe (`1.00×` ; `< 1.00×` = meilleur que la référence)."
            if baseline_lang
            else "Les ratios prennent le meilleur langage de chaque colonne comme référence (`1.00×`)."
        )
        md_lines.append(
            f"Résultats mesurés sur **{len(selected)} langages** "
            f"(**{args.runs}** exécutions par test : temps **médian** en ms, pic mémoire **RSS moyen** en Ko, sorties exactes vérifiées). "
            f"Les meilleures valeurs de chaque colonne (temps et RAM) sont mises en **gras**. {ref_note}\n"
        )
        for bkey, title, explanation, expected in benches:
            md_lines.append(f"## {bkey} — {title}\n")
            md_lines.append(f"{explanation} *(Sortie vérifiée : `{expected}`)*\n")
            md_lines.append("| Langage | Temps (ms) | Ratio temps | RSS moyen | Ratio RSS |")
            md_lines.append("| :--- | ---: | ---: | ---: | ---: |")
            valid = [(l, r) for l, r in results[bkey].items() if r is not None]
            best_ms = min((r[0] for _, r in valid), default=1.0)
            best_rss = min((r[1] for _, r in valid), default=1)
            base_entry = results[bkey].get(baseline_lang) if baseline_lang else None
            ref_ms = base_entry[0] if base_entry is not None else best_ms
            ref_rss = base_entry[1] if base_entry is not None else best_rss
            for l in selected:
                r = results[bkey].get(l)
                if r is None:
                    continue
                ms, rss = r
                t_ratio = ms / ref_ms if ref_ms > 0 else 1.0
                r_ratio = rss / ref_rss if ref_rss > 0 else 1.0
                label = langs[l]["label"]
                ms_s = f"**{ms:.2f} ms**" if ms == best_ms else f"{ms:.2f} ms"
                t_ratio_s = f"**{t_ratio:.2f}×**" if ms == best_ms else f"{t_ratio:.2f}×"
                rss_s = f"**{rss} Ko**" if rss == best_rss else f"{rss} Ko"
                r_ratio_s = f"**{r_ratio:.2f}×**" if rss == best_rss else f"{r_ratio:.2f}×"
                md_lines.append(f"| {label} | {ms_s} | {t_ratio_s} | {rss_s} | {r_ratio_s} |")
            md_lines.append("")

        md_text = "\n".join(md_lines)
        if args.out:
            out_path = pathlib.Path(args.out)
            out_path.parent.mkdir(parents=True, exist_ok=True)
            out_path.write_text(md_text, encoding="utf-8")
            print(f"[benchmarks] Rapport Markdown écrit dans {out_path}")
        if args.markdown:
            print(md_text)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
