fn main() {
    const N: usize = 1_000_000;
    let mut is_prime = vec![1u8; N + 1];
    is_prime[0] = 0;
    is_prime[1] = 0;
    let mut p = 2usize;
    while p * p <= N {
        if is_prime[p] == 1 {
            let mut m = p * p;
            while m <= N {
                is_prime[m] = 0;
                m += p;
            }
        }
        p += 1;
    }
    let mut count: i64 = 0;
    for i in 2..=N {
        if is_prime[i] == 1 {
            count += 1;
        }
    }
    println!("{}", count);
}
