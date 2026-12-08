# Benchmark Python 3 : approximation de Pi par série de Leibniz (20 millions d'itérations f64)

def compute_pi(iters: int) -> float:
    total = 0.0
    sign = 1.0
    for i in range(iters):
        total += sign / (2.0 * float(i) + 1.0)
        sign = -sign
    return 4.0 * total


def main() -> None:
    iters = 20000000
    pi = compute_pi(iters)
    scaled = int(pi * 1000000.0)
    print(f"pi*1e6 = {scaled}")


if __name__ == "__main__":
    main()
