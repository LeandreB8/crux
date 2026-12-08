// Benchmark Rust : approximation de Pi par série de Leibniz (20 millions d'itérations f64)

fn compute_pi(iters: i64) -> f64 {
    let mut sum: f64 = 0.0;
    let mut sign: f64 = 1.0;
    for i in 0..iters {
        sum += sign / (2.0 * (i as f64) + 1.0);
        sign = -sign;
    }
    4.0 * sum
}

fn main() {
    let iters: i64 = 20000000;
    let pi: f64 = compute_pi(iters);
    let scaled: i64 = (pi * 1000000.0) as i64;
    println!("pi*1e6 = {}", scaled);
}
