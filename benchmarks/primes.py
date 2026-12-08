# Benchmark Python 3 : comptage des nombres premiers jusqu'à 200 000 (boucles & modulo)

def is_prime(n: int) -> bool:
    if n < 2:
        return False
    d = 2
    while d * d <= n:
        if n % d == 0:
            return False
        d += 1
    return True


def main() -> None:
    limit = 200000
    count = 0
    for i in range(2, limit):
        if is_prime(i):
            count += 1
    print(f"primes(< {limit}) = {count}")


if __name__ == "__main__":
    main()
