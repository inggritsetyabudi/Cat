#include <iostream>
#include <vector>
#include <cstdint>
int main(){
    std::vector<int32_t> v;
    for(int32_t i=0;i<10000000;i++) v.push_back(i);
    int64_t total=0;
    for(int32_t x: v) total+=x;
    std::cout << total << "\n"; return 0;
}
