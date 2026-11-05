/* XCODE bytecode engine. Shared by capable targets and host regression tests.
 * LPC824 (8 KB RAM) is NCC-only; this engine requires an explicit RAM budget. */
#ifdef XCODE_MODE
#include "xcode_runner.h"
#include "wasm_export.h"
#include <string.h>
#include <stdio.h>

#ifndef XCODE_HEAP_SIZE
#define XCODE_HEAP_SIZE (1024u * 1024u)
#endif
#ifndef XCODE_STACK_SIZE
#define XCODE_STACK_SIZE (64u * 1024u)
#endif
#ifndef XCODE_MAX_IMAGE_SIZE
#define XCODE_MAX_IMAGE_SIZE (1024u * 1024u)
#endif

static union { uint64_t align; uint8_t bytes[XCODE_HEAP_SIZE]; } pool;
static wasm_module_t module;
static wasm_module_inst_t instance;
static wasm_exec_env_t env;
static wasm_function_inst_t init_fn, run_fn;
static uint8_t *module_bytes;
static SystemAPI_t system_api;
static bool initialized, ready;
static char error[256];
static uint32_t le32(const uint8_t *p) {
    return p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}
static int32_t get_di(wasm_exec_env_t caller, int32_t index) {
    if(index < 0 || (uint32_t)index >= PLC_DI_COUNT || !system_api.get_di) {
        wasm_runtime_set_exception(wasm_runtime_get_module_inst(caller), "XCODE: DI unavailable or index out of range");
        return 0;
    }
    return system_api.get_di((uint8_t)index);
}
static void set_do(wasm_exec_env_t caller, int32_t index, int32_t value) {
    if(index < 0 || (uint32_t)index >= PLC_DO_COUNT || !system_api.set_do) {
        wasm_runtime_set_exception(wasm_runtime_get_module_inst(caller), "XCODE: DO unavailable or index out of range");
        return;
    }
    system_api.set_do((uint8_t)index, value != 0);
}
static NativeSymbol symbols[] = {
    {"get_di", (void *)get_di, "(i)i", NULL},
    {"set_do", (void *)set_do, "(ii)", NULL},
};
const char *xcode_runner_error(void) { return error; }
void xcode_runner_shutdown(void) {
    ready = false;
    if(env) wasm_runtime_destroy_exec_env(env);
    if(instance) wasm_runtime_deinstantiate(instance);
    if(module) wasm_runtime_unload(module);
    if(module_bytes) wasm_runtime_free(module_bytes);
    if(initialized) wasm_runtime_destroy();
    env = NULL; instance = NULL; module = NULL; module_bytes = NULL;
    init_fn = NULL; run_fn = NULL; initialized = false;
    memset(&system_api, 0, sizeof system_api);
}
static bool fail(const char *message) {
    if(message && message != error) snprintf(error, sizeof error, "%s", message);
    xcode_runner_shutdown(); return false;
}
bool xcode_runner_load(const uint8_t *image, size_t size, const SystemAPI_t *api) {
    xcode_runner_shutdown(); error[0] = 0;
    if(!image || size < 16 || size > XCODE_MAX_IMAGE_SIZE || le32(image) != 0x57415300u ||
       le32(image+4) != size-8 || memcmp(image+8, "\0asm\1\0\0\0", 8))
        return fail("Invalid XCODE image header, length or WASM version");
    RuntimeInitArgs args;
    memset(&args, 0, sizeof args);
    args.mem_alloc_type = Alloc_With_Pool;
    args.mem_alloc_option.pool.heap_buf = pool.bytes;
    args.mem_alloc_option.pool.heap_size = sizeof pool.bytes;
    args.native_module_name = "tizi";
    args.native_symbols = symbols;
    args.n_native_symbols = sizeof symbols / sizeof symbols[0];
    if(!wasm_runtime_full_init(&args)) return fail("WAMR initialization failed: check target memory budget");
    initialized = true;
    if(api) system_api = *api;
    module_bytes = wasm_runtime_malloc((uint32_t)(size-8));
    if(!module_bytes) return fail("Insufficient WAMR heap for writable bytecode copy");
    memcpy(module_bytes, image+8, size-8);
    module = wasm_runtime_load(module_bytes, (uint32_t)(size-8), error, sizeof error);
    if(!module) return fail(error);
    instance = wasm_runtime_instantiate(module, XCODE_STACK_SIZE, 0, error, sizeof error);
    if(!instance) return fail(error);
    init_fn = wasm_runtime_lookup_function(instance, "plc_init");
    run_fn = wasm_runtime_lookup_function(instance, "plc_run");
    if(!init_fn || !run_fn || wasm_func_get_param_count(init_fn,instance) != 0 ||
       wasm_func_get_result_count(init_fn,instance) != 0 || wasm_func_get_param_count(run_fn,instance) != 1 ||
       wasm_func_get_result_count(run_fn,instance) != 0)
        return fail("Missing or invalid plc_init/plc_run exports");
    wasm_valkind_t type;
    wasm_func_get_param_types(run_fn,instance,&type);
    if(type != WASM_I32) return fail("plc_run must take an i32 millisecond timestamp");
    env = wasm_runtime_create_exec_env(instance, XCODE_STACK_SIZE);
    if(!env) return fail("Cannot allocate WASM execution stack");
    uint32_t unused = 0;
    if(!wasm_runtime_call_wasm(env,init_fn,0,&unused)) return fail(wasm_runtime_get_exception(instance));
    /* WAMR may leave a diagnostic in the buffer even when instantiation succeeds. */
    error[0] = 0;
    ready = true; return true;
}
bool xcode_runner_loop(uint32_t tick_ms) {
    if(!ready) return false;
    uint32_t argv[1] = {tick_ms};
    if(!wasm_runtime_call_wasm(env,run_fn,1,argv)) return fail(wasm_runtime_get_exception(instance));
    return true;
}

/* Typed calls keep native pointers and WASM addresses on their respective sides. */
static bool debug_call(const char *name, uint32_t argc, wasm_val_t *args,
                       uint32_t result_count, wasm_val_t *result) {
    if(!ready) return false;
    wasm_function_inst_t fn = wasm_runtime_lookup_function(instance,name);
    if(!fn || wasm_func_get_param_count(fn,instance)!=argc ||
       wasm_func_get_result_count(fn,instance)!=result_count)
        return fail("Missing or incompatible SmartSim debug exports");
    wasm_valkind_t types[3];
    if(argc>3) return fail("Invalid debug argument count");
    wasm_func_get_param_types(fn,instance,types);
    for(uint32_t i=0;i<argc;i++) if(types[i]!=args[i].kind) return fail("Invalid debug argument type");
    if(result_count) {
        wasm_func_get_result_types(fn,instance,types);
        if(types[0]!=result->kind) return fail("Invalid debug result type");
    }
    if(!wasm_runtime_call_wasm_a(env,fn,result_count,result,argc,args))
        return fail(wasm_runtime_get_exception(instance));
    return true;
}
static bool debug_u32(const char *name, bool indexed, uint32_t index, uint32_t *value) {
    wasm_val_t arg = {.kind=WASM_I32}, result = {.kind=WASM_I32}; arg.of.i32=index;
    if(!debug_call(name,indexed ? 1 : 0,&arg,1,&result)) return false;
    *value=(uint32_t)result.of.i32; return true;
}
bool xcode_runner_period(uint32_t *ms) {return debug_u32("plc_period_ms",false,0,ms);}
bool xcode_debug_metadata(uint32_t *count, uint32_t *interval_ms) {
    return debug_u32("tizi_debug_count",false,0,count) &&
           debug_u32("tizi_debug_interval",false,0,interval_ms);
}
bool xcode_debug_info(uint32_t index, char *name, size_t capacity, uint32_t *type, uint32_t *io) {
    uint32_t address;
    if(!debug_u32("tizi_debug_name",true,index,&address) ||
       !debug_u32("tizi_debug_type",true,index,type) ||
       !debug_u32("tizi_debug_io",true,index,io)) return false;
    if(!wasm_runtime_validate_app_str_addr(instance,address)) return fail("Invalid debug name address");
    const char *text=wasm_runtime_addr_app_to_native(instance,address);
    if(strlen(text)>=capacity) return fail("Debug variable name too long");
    memcpy(name,text,strlen(text)+1); return true;
}
bool xcode_debug_read(uint32_t index,double *value) {
    wasm_val_t arg = {.kind=WASM_I32}, result = {.kind=WASM_F64}; arg.of.i32=index;
    if(!debug_call("tizi_debug_read",1,&arg,1,&result)) return false;
    *value=result.of.f64; return true;
}
bool xcode_debug_write(uint32_t index,double value) {
    wasm_val_t args[2]={{.kind=WASM_I32},{.kind=WASM_F64}};
    args[0].of.i32=index;args[1].of.f64=value;
    return debug_call("tizi_debug_write",2,args,0,NULL);
}
bool xcode_debug_read_text(uint32_t index,char *text,size_t capacity) {
    uint32_t address;
    if(!debug_u32("tizi_debug_read_text",true,index,&address)) return false;
    if(!wasm_runtime_validate_app_str_addr(instance,address)) return fail("Invalid debug value address");
    const char *source=wasm_runtime_addr_app_to_native(instance,address);
    if(strlen(source)>=capacity) return fail("Debug value too long");
    memcpy(text,source,strlen(source)+1);return true;
}
bool xcode_debug_write_text(uint32_t index,const char *text,bool force,bool *accepted) {
    uint32_t address;size_t size=strlen(text)+1;
    if(size>1024) return fail("Debug value too long");
    if(!debug_u32("tizi_debug_buffer",false,0,&address)) return false;
    if(!wasm_runtime_validate_app_addr(instance,address,(uint32_t)size)) return fail("Invalid debug buffer");
    memcpy(wasm_runtime_addr_app_to_native(instance,address),text,size);
    wasm_val_t args[2]={{.kind=WASM_I32},{.kind=WASM_I32}},result={.kind=WASM_I32};
    args[0].of.i32=index;args[1].of.i32=force;
    if(!debug_call("tizi_debug_write_text",2,args,1,&result)) return false;
    *accepted=result.of.i32!=0;return true;
}
bool xcode_debug_release(uint32_t index) {
    wasm_val_t arg={.kind=WASM_I32};arg.of.i32=index;
    return debug_call("tizi_debug_release",1,&arg,0,NULL);
}
bool xcode_runner_ready(void){return ready;}
bool xcode_debug_request(uint8_t op,uint16_t index,uint8_t *buffer,uint16_t *length) {
    if(!ready || *length>264 || !wasm_runtime_lookup_function(instance,"plc_debug_request"))return false;
    uint32_t address;
    if(!debug_u32("plc_debug_buffer",false,0,&address) || !wasm_runtime_validate_app_addr(instance,address,264))return false;
    memcpy(wasm_runtime_addr_app_to_native(instance,address),buffer,*length);
    wasm_val_t args[3]={{.kind=WASM_I32},{.kind=WASM_I32},{.kind=WASM_I32}},result={.kind=WASM_I32};
    args[0].of.i32=op;args[1].of.i32=index;args[2].of.i32=*length;
    if(!debug_call("plc_debug_request",3,args,1,&result) || result.of.i32<0 || result.of.i32>264)return false;
    *length=(uint16_t)result.of.i32;
    memcpy(buffer,wasm_runtime_addr_app_to_native(instance,address),*length);return true;
}
#endif
