#include <iostream>
#include <unordered_map>
#include <cstdint>
int main(){
    std::unordered_map<int32_t,int32_t> m;
    for(int32_t i=0;i<100000;i++) m.insert({i,i*2});
    int64_t total=0;
    for(int32_t i=0;i<100000;i++){
        auto it=m.find(i);
        total += (it==m.end() ? 1 : it->second);
    }
    std::cout << total << "\n"; return 0;
}
