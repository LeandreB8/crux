# Benchmarks Crux

Résultats mesurés sur **10 langages** (médiane sur **5** exécutions, sorties exactes vérifiées). Chaque tableau est trié **du plus rapide au plus lent**. Le **RSS** (*Resident Set Size*) indique le pic réel de mémoire vive (RAM) utilisé en Ko.

## sieve — Crible d'Ératosthène (N = 1 000 000)

Trouve et compte tous les nombres premiers jusqu'à 1 000 000 dans un tableau d'octets. Mesure la vitesse des boucles serrées et des accès mémoire séquentiels/aléatoires. *(Sortie vérifiée : `78498`)*

| Rang | Langage | Temps (ms) | Relatif | Pic RAM (RSS) |
| ---: | :--- | ---: | ---: | ---: |
| 1 | C (gcc -O3) | 2.03 ms | 1.00× | 3012 Ko |
| 2 | ZC (--opt O3 --flto) | 2.04 ms | 1.00× | 3104 Ko |
| 3 | **Crux (--release)** | 2.32 ms | 1.14× | 2976 Ko |
| 4 | Rust (rustc -O3) | 2.47 ms | 1.21× | 3336 Ko |
| 5 | C++ (g++ -O3) | 2.74 ms | 1.35× | 4936 Ko |
| 6 | JavaScript (Node.js) | 41.13 ms | 20.22× | 53864 Ko |
| 7 | Java (JVM) | 42.42 ms | 20.85× | 44528 Ko |
| 8 | Lua | 54.91 ms | 26.99× | 13364 Ko |
| 9 | Ruby | 159.16 ms | 78.25× | 21320 Ko |
| 10 | Python 3 | 296.44 ms | 145.74× | 11300 Ko |

## fib — Fibonacci récursif — fib(38)

Calcule le 38e nombre de Fibonacci par récursion naïve (des dizaines de millions d'appels). Mesure le coût brut des appels de fonctions et de la pile. *(Sortie vérifiée : `39088169`)*

| Rang | Langage | Temps (ms) | Relatif | Pic RAM (RSS) |
| ---: | :--- | ---: | ---: | ---: |
| 1 | ZC (--opt O3 --flto) | 0.39 ms | 1.00× | 2092 Ko |
| 2 | C++ (g++ -O3) | 62.83 ms | 160.73× | 4104 Ko |
| 3 | C (gcc -O3) | 65.76 ms | 168.22× | 2096 Ko |
| 4 | **Crux (--release)** | 68.27 ms | 174.65× | 1952 Ko |
| 5 | Rust (rustc -O3) | 108.28 ms | 277.01× | 2456 Ko |
| 6 | Java (JVM) | 179.39 ms | 458.91× | 41580 Ko |
| 7 | JavaScript (Node.js) | 525.77 ms | 1345.02× | 50984 Ko |
| 8 | Lua | 2602.26 ms | 6657.10× | 2624 Ko |
| 9 | Ruby | 3704.41 ms | 9476.61× | 13484 Ko |
| 10 | Python 3 | 4451.08 ms | 11386.76× | 10012 Ko |

## particles — Simulation physique POO (5 000 particules × 100 pas)

Met à jour la position et la vitesse de 5 000 objets Particle sur 100 étapes avec gravité et rebonds en virgule flottante f64. Mesure le coût des méthodes POO et du calcul flottant. *(Sortie vérifiée : `3751856`)*

| Rang | Langage | Temps (ms) | Relatif | Pic RAM (RSS) |
| ---: | :--- | ---: | ---: | ---: |
| 1 | C (gcc -O3) | 0.84 ms | 1.00× | 2336 Ko |
| 2 | **Crux (--release)** | 0.84 ms | 1.01× | 2192 Ko |
| 3 | ZC (--opt O3 --flto) | 0.88 ms | 1.05× | 2336 Ko |
| 4 | C++ (g++ -O3) | 1.56 ms | 1.86× | 4232 Ko |
| 5 | Rust (rustc -O3) | 1.82 ms | 2.17× | 2592 Ko |
| 6 | Lua | 35.43 ms | 42.41× | 3808 Ko |
| 7 | JavaScript (Node.js) | 39.09 ms | 46.78× | 56724 Ko |
| 8 | Java (JVM) | 39.27 ms | 47.00× | 41948 Ko |
| 9 | Python 3 | 94.78 ms | 113.43× | 11404 Ko |
| 10 | Ruby | 114.52 ms | 137.05× | 14048 Ko |

## hashmap — Table de hachage (150 000 insertions + 150 000 recherches)

Insère 150 000 paires clé/valeur (générées par un LCG déterministe) dans une table de hachage puis effectue 150 000 lookups. Mesure l'efficacité du hachage et de la mémoire dynamique. *(Sortie vérifiée : `15254023125`)*

| Rang | Langage | Temps (ms) | Relatif | Pic RAM (RSS) |
| ---: | :--- | ---: | ---: | ---: |
| 1 | ZC (--opt O3 --flto) | 6.17 ms | 1.00× | 6544 Ko |
| 2 | **Crux (--release)** | 8.59 ms | 1.39× | 5176 Ko |
| 3 | C (gcc -O3) | 8.76 ms | 1.42× | 5152 Ko |
| 4 | Rust (rustc -O3) | 11.37 ms | 1.84× | 5852 Ko |
| 5 | Lua | 15.01 ms | 2.43× | 4480 Ko |
| 6 | C++ (g++ -O3) | 15.50 ms | 2.51× | 7044 Ko |
| 7 | JavaScript (Node.js) | 63.63 ms | 10.31× | 63196 Ko |
| 8 | Java (JVM) | 81.57 ms | 13.22× | 66048 Ko |
| 9 | Ruby | 95.05 ms | 15.40× | 18256 Ko |
| 10 | Python 3 | 146.08 ms | 23.67× | 17816 Ko |

## strings — Traitement de chaînes & parsing (50 000 lignes)

Exécute 50 000 fois un pipeline trim() + split(',') + conversion texte vers entier sur une ligne CSV puis somme les valeurs. Mesure la performance des chaînes et du parsing. *(Sortie vérifiée : `13500000`)*

| Rang | Langage | Temps (ms) | Relatif | Pic RAM (RSS) |
| ---: | :--- | ---: | ---: | ---: |
| 1 | ZC (--opt O3 --flto) | 1.38 ms | 1.00× | 2080 Ko |
| 2 | Rust (rustc -O3) | 1.84 ms | 1.33× | 2468 Ko |
| 3 | **Crux (--release)** | 3.79 ms | 2.74× | 1976 Ko |
| 4 | C (gcc -O3) | 4.58 ms | 3.32× | 2292 Ko |
| 5 | C++ (g++ -O3) | 6.97 ms | 5.05× | 4228 Ko |
| 6 | Lua | 50.48 ms | 36.53× | 2760 Ko |
| 7 | JavaScript (Node.js) | 52.47 ms | 37.97× | 54236 Ko |
| 8 | Python 3 | 63.66 ms | 46.07× | 10172 Ko |
| 9 | Java (JVM) | 84.97 ms | 61.50× | 59012 Ko |
| 10 | Ruby | 127.78 ms | 92.48× | 13664 Ko |

## arenas — Allocations temporaires intensives (30 000 itérations)

Alloue 30 000 fois un tableau temporaire de 64 entiers et une chaîne formatée puis libère tout à la fin de chaque itération. Mesure la vitesse de l'allocateur (arènes mem {} vs tas/GC). *(Sortie vérifiée : `902467979`)*

| Rang | Langage | Temps (ms) | Relatif | Pic RAM (RSS) |
| ---: | :--- | ---: | ---: | ---: |
| 1 | ZC (--opt O3 --flto) | 0.66 ms | 1.00× | 2072 Ko |
| 2 | **Crux (--release)** | 2.33 ms | 3.53× | 1960 Ko |
| 3 | C (gcc -O3) | 4.72 ms | 7.16× | 2104 Ko |
| 4 | C++ (g++ -O3) | 5.65 ms | 8.57× | 4056 Ko |
| 5 | Rust (rustc -O3) | 6.56 ms | 9.96× | 2484 Ko |
| 6 | JavaScript (Node.js) | 47.26 ms | 71.69× | 57556 Ko |
| 7 | Lua | 54.07 ms | 82.02× | 2648 Ko |
| 8 | Java (JVM) | 99.68 ms | 151.21× | 84808 Ko |
| 9 | Python 3 | 165.39 ms | 250.89× | 10168 Ko |
| 10 | Ruby | 181.10 ms | 274.72× | 14984 Ko |
