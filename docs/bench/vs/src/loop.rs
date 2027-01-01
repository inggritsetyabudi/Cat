fn main(){
    let base: i64 = 3;
    let f = |n: i64| n * base + 1;
    let mut total: i64 = 0;
    for i in 0..100_000_000i64 { total = (total + f(i)) % 1_000_000_007; }
    println!("{}", total);
}
