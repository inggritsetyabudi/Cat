use std::collections::HashMap;
fn main(){
    let mut m: HashMap<i32,i32> = HashMap::new();
    for i in 0..100_000i32 { m.insert(i, i*2); }
    let mut total: i64 = 0;
    for i in 0..100_000i32 {
        total += match m.get(&i) { Some(x) => *x as i64, None => 1 };
    }
    println!("{}", total);
}
