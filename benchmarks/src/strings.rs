fn main() {
    let mut total: i64 = 0;
    for _ in 0..50_000 {
        let line = "  12,34,56,78,90  ";
        let clean = line.trim();
        for part in clean.split(',') {
            let v: i32 = part.parse().unwrap();
            total += v as i64;
        }
    }
    println!("{}", total);
}
