// Benchmark Rust : comptage des nombres premiers jusqu'à 200 000 (boucles & modulo)

fn is_prime(n: i64) -> bool {
    if n < 2 {
        return false;
    }
    let mut d: i64 = 2;
    while d * d <= n {
        if n % d == 0 {
            return false;
        }
        d += 1;
    }
    true
}

fn main() {
    let limit: i64 = 200000;
    let mut count: i64 = 0;
    for i in 2..limit {
        if is_prime(i) {
            count += 1;
        }
    }
    println!("primes(< {}) = {}", limit, count);
}
