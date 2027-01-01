#include <stdio.h>
#include <stddef.h>
int main(void){
    size_t total=0;
    char buf[64];
    for(int i=0;i<1000000;i++){
        int n=snprintf(buf,sizeof buf,"value-%d-abcdefghijklmnopqrstuvwxyz",i);
        total+=(size_t)n;
    }
    printf("%zu\n",total); return 0;
}
