#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
int main(void){
    size_t cap=0,len=0; int32_t *v=NULL;
    for(int32_t i=0;i<10000000;i++){
        if(len==cap){ cap=cap?cap*2:8; v=realloc(v,cap*sizeof *v); if(!v) return 1; }
        v[len++]=i;
    }
    int64_t total=0;
    for(size_t i=0;i<len;i++) total+=v[i];
    printf("%lld\n",(long long)total);
    free(v); return 0;
}
