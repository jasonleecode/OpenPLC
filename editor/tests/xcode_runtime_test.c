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
