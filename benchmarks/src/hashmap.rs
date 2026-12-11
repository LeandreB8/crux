use std::collections::HashMap;

fn main() {
    const N: i64 = 150_000;
    let mut map: HashMap<i64, i64> = HashMap::new();
    let mut k: i64 = 1;
    for i in 0..N {
        k = (k * 1103515245 + 12345) % 2147483647;
        map.insert(k % 100000, i);
    }
    let mut sum: i64 = 0;
    k = 1;
    for _ in 0..N {
        k = (k * 1103515245 + 12345) % 2147483647;
        if let Some(&v) = map.get(&(k % 100000)) {
            sum += v;
        }
    }
    println!("{}", sum);
}
