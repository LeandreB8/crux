# Benchmarks Crux

Résultats mesurés sur **5 langages** (**100** exécutions par test : temps **médian** en ms, pic mémoire **RSS moyen** en Ko, sorties exactes vérifiées). Les meilleures valeurs de chaque colonne (temps et RAM) sont mises en **gras**. Les ratios (**Ratio temps** et **Ratio RSS**) prennent **C (gcc -O3)** comme référence fixe (`1.00×` ; `< 1.00×` = meilleur que la référence).

## sieve — Crible d'Ératosthène (N = 1 000 000)

Trouve et compte tous les nombres premiers jusqu'à 1 000 000 dans un tableau d'octets. Mesure la vitesse des boucles serrées et des accès mémoire séquentiels/aléatoires. *(Sortie vérifiée : `78498`)*

| Langage | Temps (ms) | Ratio temps | RSS moyen | Ratio RSS |
| :--- | ---: | ---: | ---: | ---: |
| C (gcc -O3) | 2.01 ms | 1.00× | 3082 Ko | 1.00× |
| Crux (--release) | 2.27 ms | 1.13× | **2952 Ko** | **0.96×** |
| ZC (--opt O3 --flto) | **1.99 ms** | **0.99×** | 3122 Ko | 1.01× |
| C++ (g++ -O3) | 2.57 ms | 1.28× | 4953 Ko | 1.61× |
| Rust (rustc -O3) | 2.14 ms | 1.07× | 3362 Ko | 1.09× |

## fib — Fibonacci récursif — fib(38)

Calcule le 38e nombre de Fibonacci par récursion naïve (des dizaines de millions d'appels). Mesure le coût brut des appels de fonctions et de la pile. *(Sortie vérifiée : `39088169`)*

| Langage | Temps (ms) | Ratio temps | RSS moyen | Ratio RSS |
| :--- | ---: | ---: | ---: | ---: |
| C (gcc -O3) | 63.97 ms | 1.00× | 2103 Ko | 1.00× |
| Crux (--release) | 63.82 ms | 1.00× | **1966 Ko** | **0.93×** |
| ZC (--opt O3 --flto) | **0.39 ms** | **0.01×** | 2094 Ko | 1.00× |
| C++ (g++ -O3) | 64.60 ms | 1.01× | 4097 Ko | 1.95× |
| Rust (rustc -O3) | 108.57 ms | 1.70× | 2441 Ko | 1.16× |

## particles — Simulation physique POO (5 000 particules × 100 pas)

Met à jour la position et la vitesse de 5 000 objets Particle sur 100 étapes avec gravité et rebonds en virgule flottante f64. Mesure le coût des méthodes POO et du calcul flottant. *(Sortie vérifiée : `3751856`)*

| Langage | Temps (ms) | Ratio temps | RSS moyen | Ratio RSS |
| :--- | ---: | ---: | ---: | ---: |
| C (gcc -O3) | **0.84 ms** | **1.00×** | 2317 Ko | 1.00× |
| Crux (--release) | 0.87 ms | 1.04× | **2190 Ko** | **0.95×** |
| ZC (--opt O3 --flto) | 0.98 ms | 1.17× | 2355 Ko | 1.02× |
| C++ (g++ -O3) | 1.40 ms | 1.67× | 4202 Ko | 1.81× |
| Rust (rustc -O3) | 1.93 ms | 2.30× | 2610 Ko | 1.13× |

## hashmap — Table de hachage (150 000 insertions + 150 000 recherches)

Insère 150 000 paires clé/valeur (générées par un LCG déterministe) dans une table de hachage puis effectue 150 000 lookups. Mesure l'efficacité du hachage et de la mémoire dynamique. *(Sortie vérifiée : `15254023125`)*

| Langage | Temps (ms) | Ratio temps | RSS moyen | Ratio RSS |
| :--- | ---: | ---: | ---: | ---: |
| C (gcc -O3) | 8.99 ms | 1.00× | **5144 Ko** | **1.00×** |
| Crux (--release) | 8.95 ms | 1.00× | 5154 Ko | 1.00× |
| ZC (--opt O3 --flto) | **6.51 ms** | **0.72×** | 6804 Ko | 1.32× |
| C++ (g++ -O3) | 13.62 ms | 1.51× | 7025 Ko | 1.37× |
| Rust (rustc -O3) | 10.62 ms | 1.18× | 5818 Ko | 1.13× |

## strings — Traitement de chaînes & parsing (50 000 lignes)

Exécute 50 000 fois un pipeline trim() + split(',') + conversion texte vers entier sur une ligne CSV puis somme les valeurs. Mesure la performance des chaînes et du parsing. *(Sortie vérifiée : `13500000`)*

| Langage | Temps (ms) | Ratio temps | RSS moyen | Ratio RSS |
| :--- | ---: | ---: | ---: | ---: |
| C (gcc -O3) | 4.05 ms | 1.00× | 2268 Ko | 1.00× |
| Crux (--release) | 3.23 ms | 0.80× | **1972 Ko** | **0.87×** |
| ZC (--opt O3 --flto) | **1.35 ms** | **0.33×** | 2097 Ko | 0.92× |
| C++ (g++ -O3) | 6.26 ms | 1.55× | 4210 Ko | 1.86× |
| Rust (rustc -O3) | 1.86 ms | 0.46× | 2496 Ko | 1.10× |

## arenas — Allocations temporaires intensives (30 000 itérations)

Alloue 30 000 fois un tableau temporaire de 64 entiers et une chaîne formatée puis libère tout à la fin de chaque itération. Mesure la vitesse de l'allocateur (arènes mem {} vs tas/GC). *(Sortie vérifiée : `902467979`)*

| Langage | Temps (ms) | Ratio temps | RSS moyen | Ratio RSS |
| :--- | ---: | ---: | ---: | ---: |
| C (gcc -O3) | 4.84 ms | 1.00× | 2097 Ko | 1.00× |
| Crux (--release) | 2.27 ms | 0.47× | **1975 Ko** | **0.94×** |
| ZC (--opt O3 --flto) | **0.65 ms** | **0.14×** | 2096 Ko | 1.00× |
| C++ (g++ -O3) | 5.25 ms | 1.09× | 4094 Ko | 1.95× |
| Rust (rustc -O3) | 6.28 ms | 1.30× | 2559 Ko | 1.22× |
