#include <assert.h>
#include <string.h>
int main(void){
    char b[5]={'x','x','x','x','x'};
    strncpy(b,"abc",0);assert(b[0]=='x');
    strncpy(b,"abcdef",3);assert(!memcmp(b,"abcxx",5));
    strncpy(b,"a",4);assert(!memcmp(b,"a\0\0\0x",5));
    assert(strncmp("a","b",0)==0);assert(strncmp("abc","abd",2)==0);
    assert(strncmp("abc","abd",3)<0);assert(strncmp("abc","ab",3)>0);
    memcpy(b,"abcde",5);
    assert(memmove(b+1,b,4)==b+1 && !memcmp(b,"aabcd",5));
    assert(memmove(b,b+1,4)==b && !memcmp(b,"abcdd",5));
    assert(memmove(b,b,5)==b && !memcmp(b,"abcdd",5));
    assert(memmove(b+2,b,0)==b+2 && !memcmp(b,"abcdd",5));
    return 0;
}
