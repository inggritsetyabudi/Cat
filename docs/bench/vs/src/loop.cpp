#include <iostream>
#include <cstdint>
int main(){
    const int64_t base=3;
    auto f=[&](int64_t n){ return n*base+1; };
    int64_t total=0;
    for(int64_t i=0;i<100000000;i++) total=(total+f(i))%1000000007;
    std::cout << total << "\n"; return 0;
}
