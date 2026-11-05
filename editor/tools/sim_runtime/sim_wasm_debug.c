/* Debug access runs inside the same WASM instance as the PLC program. */
#include "sim_values.h"
#include <stdint.h>
extern unsigned long long common_ticktime__;
extern void sim_bind_vars(void);
static char buffer[1024];
uint32_t tizi_debug_count(void)
{
    sim_bind_vars();
    return (uint32_t)sim_var_count;
}
uint32_t tizi_debug_interval(void)
{
    return (uint32_t)(common_ticktime__ / 1000000ULL);
}
const char *tizi_debug_name(uint32_t i)
{
    return i < sim_var_count ? sim_vars[i].name : "";
}
uint32_t tizi_debug_type(uint32_t i)
{
    return i < sim_var_count ? sim_vars[i].type : 99;
}
uint32_t tizi_debug_io(uint32_t i)
{
    return i < sim_var_count ? sim_vars[i].io : 0;
}
char *tizi_debug_buffer(void)
{
    return buffer;
}
const char *tizi_debug_read_text(uint32_t i)
{
    if (i >= sim_var_count || !sim_value_read(&sim_vars[i], buffer, sizeof buffer)) __builtin_trap();
    return buffer;
}
uint32_t tizi_debug_write_text(uint32_t i, uint32_t force)
{
    return i < sim_var_count && sim_value_write(&sim_vars[i], buffer, force != 0);
}
void tizi_debug_release(uint32_t i)
{
    if (i >= sim_var_count) __builtin_trap();
    sim_value_release(&sim_vars[i]);
}
/* Compatibility for existing engine clients using the original numeric API. */
double tizi_debug_read(uint32_t i)
{
    return strtod(tizi_debug_read_text(i), NULL);
}
void tizi_debug_write(uint32_t i, double value)
{
    snprintf(buffer, sizeof buffer, "%.17g", value);
    if (!tizi_debug_write_text(i, 0)) __builtin_trap();
}
