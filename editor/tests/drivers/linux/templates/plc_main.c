/* TiZi NCC module ABI v2; the runtime owns scheduling, transports and I/O. */
#include "tizi_abi.h"
#include "iec_std_lib.h"
#include "config.h"
TIME __CURRENT_TIME;
BOOL __DEBUG=0;
extern void config_init__(void);
extern void config_run__(unsigned long);
extern unsigned long long common_ticktime__;
extern int tizi_debug(uint8_t,uint16_t,uint8_t*,uint16_t*);
extern void plc_read_inputs(void);
extern void plc_write_outputs(void);
static const SystemAPI_t *api;
static unsigned long tick;static uint32_t previous_ms;static uint64_t elapsed_ms;
int tizi_get_di(int index){return api && api->get_di ? api->get_di((uint8_t)index):0;}
void tizi_set_do(int index,int value){if(api && api->set_do)api->set_do((uint8_t)index,value!=0);}
static void setup(const SystemAPI_t *p){api=p;tick=0;previous_ms=0;elapsed_ms=0;__CURRENT_TIME.tv_sec=__CURRENT_TIME.tv_nsec=0;uint8_t b=0;uint16_t n=0;tizi_debug(0x29,0,&b,&n);config_init__();}
static void loop(void){uint32_t ms=api->get_tick_ms();elapsed_ms+=(uint32_t)(ms-previous_ms);previous_ms=ms;__CURRENT_TIME.tv_sec=elapsed_ms/1000;__CURRENT_TIME.tv_nsec=(elapsed_ms%1000)*1000000;plc_read_inputs();config_run__(tick++);plc_write_outputs();}
uint32_t tizi_period_ms(void){return (uint32_t)(common_ticktime__/1000000ULL);}
const UserLogic_t tizi_user_api={USER_LOGIC_MAGIC,USER_LOGIC_VERSION,setup,loop,PLC_DI_COUNT,PLC_DO_COUNT,0,tizi_debug};
