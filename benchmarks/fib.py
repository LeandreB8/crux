# Benchmark Python 3 : Fibonacci récursif (n = 36)

def fib(n: int) -> int:
    if n <= 1:
        return n
    return fib(n - 1) + fib(n - 2)


def main() -> None:
    n = 36
    res = fib(n)
    print(f"fib({n}) = {res}")


if __name__ == "__main__":
    main()
