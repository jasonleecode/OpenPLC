#ifndef TIZI_RESOURCE_H
#define TIZI_RESOURCE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TZ_RESOURCE_MAGIC "TZRS"
#define TZ_RESOURCE_HEADER 20u
#define TZ_RESOURCE_MAX_IMAGE 4096u
#define TZ_RESOURCE_MAX_TIMERS 8u
/* Q/M, timer flags and timestamps, edge and counter flags, then up to
 * eight slots each for counters, INT, DINT and TIME. */
#define TZ_RESOURCE_MAX_STATE (6u + 4u * TZ_RESOURCE_MAX_TIMERS + 8u * (2u + 2u + 4u + 4u))

typedef struct {
    const uint8_t *code;
    size_t code_size;
    uint8_t *state;
    uint16_t period_ms, state_size;
    uint8_t initial_memory, inputs, outputs, timers;
    uint8_t counters, slots[3], offsets[3];
} TzResource;

typedef enum {
    TZ_RES_OK, TZ_RES_FORMAT, TZ_RES_VERSION, TZ_RES_CRC,
    TZ_RES_CAPACITY, TZ_RES_CODE
} TzResourceResult;

/* The image must stay immutable and the separate state buffer must remain
 * writable for the lifetime of the VM. Failed loads leave both VM and RAM intact. */
TzResourceResult tz_resource_load(TzResource *vm, const uint8_t *image, size_t size,
                                  uint8_t di_count, uint8_t do_count,
                                  uint8_t *state, size_t capacity);
void tz_resource_reset(TzResource *vm);
bool tz_resource_scan(TzResource *vm, uint32_t logical_ms, uint8_t inputs, uint8_t *outputs);

#endif
