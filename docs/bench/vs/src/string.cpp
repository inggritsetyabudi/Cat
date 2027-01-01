#include <iostream>
#include <string>
#include <cstddef>
int main(){
    size_t total=0;
    for(int i=0;i<1000000;i++){
        std::string s="value-"+std::to_string(i)+"-abcdefghijklmnopqrstuvwxyz";
        total+=s.size();
    }
    std::cout << total << "\n"; return 0;
}
