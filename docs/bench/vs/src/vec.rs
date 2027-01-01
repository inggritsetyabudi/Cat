fn main(){
    let mut v: Vec<i32> = Vec::new();
    for i in 0..10_000_000i32 { v.push(i); }
    let mut total: i64 = 0;
    for x in &v { total += *x as i64; }
    println!("{}", total);
}
