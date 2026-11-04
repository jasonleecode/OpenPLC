/* Compiled INTO WASM. Debug addresses never leave the module as host pointers. */
#include "sim_api.h"
#include "iec_types_all.h"
#include <stdint.h>
#include <math.h>
extern unsigned long long common_ticktime__;
extern void sim_bind_vars(void);
uint32_t tizi_debug_count(void) { sim_bind_vars(); return (uint32_t)sim_var_count; }
uint32_t tizi_debug_interval(void) { return (uint32_t)(common_ticktime__/1000000ULL); }
const char *tizi_debug_name(uint32_t i) { return i<sim_var_count ? sim_vars[i].name : ""; }
uint32_t tizi_debug_type(uint32_t i) { return i<sim_var_count ? sim_vars[i].type : 99; }
uint32_t tizi_debug_io(uint32_t i) { return i<sim_var_count ? sim_vars[i].io : 0; }
double tizi_debug_read(uint32_t i) {
    if(i>=sim_var_count) __builtin_trap();
    const SimVar *v=&sim_vars[i];
    switch(v->type) {
    case SIM_VAR_BOOL:return *(IEC_BOOL*)v->value!=0;
    case SIM_VAR_INT:return *(IEC_INT*)v->value;
    case SIM_VAR_DINT:return *(IEC_DINT*)v->value;
    case SIM_VAR_REAL:return *(IEC_REAL*)v->value;
    case SIM_VAR_LREAL:return *(IEC_LREAL*)v->value;
    }
    __builtin_trap();
}
void tizi_debug_write(uint32_t i,double value) {
    if(i>=sim_var_count) __builtin_trap();
    SimVar *v=&sim_vars[i];
    switch(v->type) {
    case SIM_VAR_BOOL:*(IEC_BOOL*)v->value=fabs(value)>0.000001;break;
    case SIM_VAR_INT:*(IEC_INT*)v->value=(IEC_INT)value;break;
    case SIM_VAR_DINT:*(IEC_DINT*)v->value=(IEC_DINT)value;break;
    case SIM_VAR_REAL:*(IEC_REAL*)v->value=(IEC_REAL)value;break;
    case SIM_VAR_LREAL:*(IEC_LREAL*)v->value=value;break;
    }
}
