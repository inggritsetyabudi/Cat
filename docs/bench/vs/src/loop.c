#include <stdio.h>
#include <stdint.h>
int main(void){
    const int64_t base=3;
    int64_t total=0;
    for(int64_t i=0;i<100000000;i++){
        total=(total + (i*base+1)) % 1000000007;
    }
    printf("%lld\n",(long long)total); return 0;
}
