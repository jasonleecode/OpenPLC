/* Native JSON transport adapter. PLC logic is loaded/executed only by WAMR. */
#include "sim_api.h"
#include "iec_types_all.h"
#include "app/xcode_runner.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
SimVar *sim_vars;
size_t sim_var_count;
unsigned long long common_ticktime__;
extern TIME __CURRENT_TIME;
static uint8_t *image;
static size_t image_size;
static bool inputs[PLC_DI_COUNT];
static bool outputs[PLC_DO_COUNT];
static char failure[256];
static bool di(uint8_t index) {return inputs[index];}
static void dout(uint8_t index,bool value) {outputs[index]=value;}
const char *sim_wasm_error(void) {return failure[0] ? failure : xcode_runner_error();}
static void remember_error(void) {snprintf(failure,sizeof failure,"%s",xcode_runner_error());}
void sim_wasm_close(void) {
    xcode_runner_shutdown();
    for(size_t i=0;i<sim_var_count;i++) free((void*)sim_vars[i].name);
    free(sim_vars);free(image);sim_vars=NULL;image=NULL;sim_var_count=0;
}
void config_init__(void) {
    failure[0]=0;memset(inputs,0,sizeof inputs);memset(outputs,0,sizeof outputs);
    SystemAPI_t api={0};api.get_di=di;api.set_do=dout;
    if(!xcode_runner_load(image,image_size,&api)) {remember_error();return;}
    uint32_t count,interval;
    if(!xcode_debug_metadata(&count,&interval)) {remember_error();return;}
    if(count>10000 || (sim_vars && count!=sim_var_count)) {snprintf(failure,sizeof failure,"Invalid variable table size");return;}
    common_ticktime__=(unsigned long long)(interval ? interval : 10)*1000000ULL;
    if(sim_vars) return;
    sim_vars=calloc(count ? count : 1,sizeof(SimVar));
    if(!sim_vars) {snprintf(failure,sizeof failure,"Cannot allocate debug table");return;}
    sim_var_count=count;
    for(uint32_t i=0;i<count;i++) {
        char name[512];uint32_t type,io;
        if(!xcode_debug_info(i,name,sizeof name,&type,&io)) {remember_error();return;}
        if(type>SIM_VAR_STRING || (io && !((io>=1 && io<=PLC_DI_COUNT) || (io>=101 && io<101+PLC_DO_COUNT)))) {
            snprintf(failure,sizeof failure,"Invalid variable type or I/O index");return;
        }
        char *copy=malloc(strlen(name)+1);if(!copy) {snprintf(failure,sizeof failure,"Cannot allocate variable name");return;}
        strcpy(copy,name);sim_vars[i].name=copy;sim_vars[i].type=(SimVarType)type;sim_vars[i].io=io;
    }
}
int sim_wasm_open(const char *path) {
    FILE *f=fopen(path,"rb");if(!f) {snprintf(failure,sizeof failure,"Cannot open WASM image");return 0;}
    fseek(f,0,SEEK_END);long size=ftell(f);rewind(f);
    if(size<16 || size>1024*1024) {fclose(f);snprintf(failure,sizeof failure,"Invalid image size");return 0;}
    image_size=(size_t)size;image=malloc(image_size);
    if(!image || fread(image,1,image_size,f)!=image_size) {fclose(f);snprintf(failure,sizeof failure,"Cannot read image");return 0;}
    fclose(f);config_init__();return !sim_wasm_error()[0];
}
void config_run__(unsigned long tick) {
    (void)tick;
    uint32_t ms=(uint32_t)((uint64_t)__CURRENT_TIME.tv_sec*1000u+__CURRENT_TIME.tv_nsec/1000000u);
    if(!xcode_runner_loop(ms)) remember_error();
}
int sim_wasm_read_text(size_t index,char *text,size_t capacity) {
    if(!xcode_debug_read_text(index,text,capacity)) {remember_error();return 0;}return 1;
}
int sim_wasm_write_text(size_t index,const char *text,int force) {
    bool accepted=false;
    if(!xcode_debug_write_text(index,text,force!=0,&accepted)) {remember_error();return 0;}
    if(accepted && sim_vars[index].io>=1 && sim_vars[index].io<=PLC_DI_COUNT)
        inputs[sim_vars[index].io-1]=!strcmp(text,"true") || !strcmp(text,"1");
    if(accepted && force)sim_vars[index].forced=1;
    return accepted;
}
void sim_wasm_release(size_t index) {
    if(!xcode_debug_release(index))remember_error();else sim_vars[index].forced=0;
}
