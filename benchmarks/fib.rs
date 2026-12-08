// Benchmark Rust : Fibonacci récursif (n = 36)

fn fib(n: i64) -> i64 {
    if n <= 1 {
        return n;
    }
    fib(n - 1) + fib(n - 2)
}

fn main() {
    let n: i64 = 36;
    let res: i64 = fib(n);
    println!("fib({}) = {}", n, res);
}
