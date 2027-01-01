fn main(){
    let mut total: usize = 0;
    for i in 0..1_000_000 {
        let s = format!("value-{}-abcdefghijklmnopqrstuvwxyz", i);
        total += s.len();
    }
    println!("{}", total);
}
