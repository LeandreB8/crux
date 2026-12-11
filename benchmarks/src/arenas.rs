fn main() {
    let mut total: i64 = 0;
    for it in 0..30_000i32 {
        let mut tmp: Vec<i32> = Vec::new();
        for j in 0..64i32 {
            tmp.push(it + j);
        }
        let tag = format!("iter={}:last={}", it, tmp[63]);
        total += (tmp[0] as i64) + (tmp[63] as i64) + (tag.len() as i64);
    }
    println!("{}", total);
}
