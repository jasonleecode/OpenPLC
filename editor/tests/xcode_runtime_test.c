/* Exercise the production engine, including cleanup, immutable input and host I/O. */
#include "app/xcode_runner.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static bool input, output;
static unsigned reads,writes;
static bool get_di(uint8_t index) { if(index) abort(); ++reads; return input; }
static void set_do(uint8_t index,bool value) { if(index) abort(); ++writes; output=value; }
#define CHECK(x) do { if(!(x)) {fprintf(stderr,"line %d: %s: %s\n",__LINE__,#x,xcode_runner_error());return 1;} }while(0)
int main(int argc,char**argv) {
    CHECK(argc==3); FILE* f=fopen(argv[1],"rb");CHECK(f);
    fseek(f,0,SEEK_END);size_t size=ftell(f);rewind(f);
    uint8_t *image=malloc(size),*original=malloc(size);CHECK(image && original);
    CHECK(fread(image,1,size,f)==size);fclose(f);memcpy(original,image,size);
    SystemAPI_t api={0};api.get_di=get_di;api.set_do=set_do;
    if(!strcmp(argv[2],"reject")) {
        CHECK(!xcode_runner_load(image,size,&api)); CHECK(strlen(xcode_runner_error())>0);
    } else if(!strcmp(argv[2],"trap")) {
        CHECK(xcode_runner_load(image,size,&api));CHECK(!xcode_runner_loop(0));
        CHECK(strlen(xcode_runner_error())>0);CHECK(!xcode_runner_loop(10));
    } else {
        for(int round=0;round<3;++round) {
            reads=writes=0;
            CHECK(xcode_runner_load(image,size,&api));
            for(int i=0;i<100;++i) {
                input=(i%3)!=0;CHECK(xcode_runner_loop(i*10));
                if(!strcmp(argv[2],"io")) CHECK(output==(input && ((i+1)%2==0)));
            }
            if(!strcmp(argv[2],"io")) CHECK(reads==100 && writes==100);
            uint8_t buffer[264];uint16_t n=0;
            CHECK(xcode_debug_request(0x20,0,buffer,&n));CHECK(n==36 && buffer[0]==1);
            unsigned count=buffer[2]|((unsigned)buffer[3]<<8);CHECK(count>0);
            for(unsigned j=0;j<count;j++) {
                n=0;CHECK(xcode_debug_request(0x26,j,buffer,&n));CHECK(n>3);
                if(n==13 && !memcmp(buffer+3,"main.COUNT",10) && buffer[0]==2) {
                    n=4;buffer[0]=10;buffer[1]=buffer[2]=buffer[3]=0;CHECK(xcode_debug_request(0x23,j,buffer,&n));
                    CHECK(xcode_runner_loop(1100));n=0;CHECK(xcode_debug_request(0x21,j,buffer,&n));CHECK(n==5 && buffer[0]==1 && buffer[1]==10);
                    n=0;CHECK(xcode_debug_request(0x24,j,buffer,&n));CHECK(xcode_runner_loop(1110));
                    n=0;CHECK(xcode_debug_request(0x21,j,buffer,&n));CHECK(buffer[0]==0 && buffer[1]==11);
                    n=5;buffer[0]=3;buffer[1]=12;buffer[2]=buffer[3]=buffer[4]=0;CHECK(xcode_debug_request(0x27,j,buffer,&n));
                    CHECK(xcode_runner_loop(1120));n=0;CHECK(xcode_debug_request(0x28,0,buffer,&n));
                    n=0;CHECK(xcode_debug_request(0x27,65535,buffer,&n));
                }
            }
            CHECK(!memcmp(original,image,size));
            xcode_runner_shutdown(); CHECK(!xcode_runner_loop(1000));
        }
        CHECK(!xcode_runner_load(image,size-1,&api));
        image[0]^=1;CHECK(!xcode_runner_load(image,size,&api));image[0]^=1;
        CHECK(xcode_runner_load(image,size,&api));xcode_runner_shutdown();
        if(!strcmp(argv[2],"io")) {
            CHECK(xcode_runner_load(image,size,NULL));CHECK(!xcode_runner_loop(0));
            CHECK(xcode_runner_load(image,size,&api));CHECK(xcode_runner_loop(0));
        }
    }
    xcode_runner_shutdown();free(image);free(original);puts("PASS production XCODE engine");return 0;
}
