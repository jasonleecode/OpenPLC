#ifndef TIZI_RESOURCE_H
#define TIZI_RESOURCE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TZ_RESOURCE_MAGIC "TZRS"
#define TZ_RESOURCE_FORMAT 1u
#define TZ_RESOURCE_HEADER 20u
#define TZ_RESOURCE_MAX_IMAGE 4096u
#define TZ_RESOURCE_MAX_TIMERS 8u
/* Q/M, timer flags and timestamps, edge and counter flags, then up to
 * eight slots each for counters, INT, DINT and TIME. REAL, bit strings and
 * v12 integer banks share the same 134-byte state budget. */
#define TZ_RESOURCE_MAX_STATE (6u + 4u * TZ_RESOURCE_MAX_TIMERS + 8u * (2u + 2u + 4u + 4u))

#define TZ_RETAIN_DESCRIPTOR 24u
#define TZ_RESOURCE_BANKS 11u
#define TZ_RETAIN_EXTENDED (TZ_RETAIN_DESCRIPTOR + 4u)
#define TZ_RETAIN_MAX (8u + TZ_RETAIN_EXTENDED + TZ_RESOURCE_MAX_STATE)

enum { TZ_VM_OK, TZ_VM_DIV_ZERO, TZ_VM_OVERFLOW, TZ_VM_MUX_RANGE, TZ_VM_SQRT_DOMAIN, TZ_VM_SHIFT_RANGE };

static inline bool tz_resource_fault_detail(uint8_t fault)
{
    return fault == TZ_VM_MUX_RANGE || fault == TZ_VM_SHIFT_RANGE;
}

typedef struct {
    const uint8_t *code;
    const uint8_t *retain; /* NULL unless the image selects RETAIN slots */
    size_t code_size;
    uint8_t *state;
    uint16_t period_ms, state_size, fault_pc;
    int32_t fault_index;
    uint8_t fault, fault_count;
    uint8_t initial_memory, inputs, outputs, timers;
    uint8_t initial_offset, counters, retain_size, memory_bits;
    uint8_t slot_counts[TZ_RESOURCE_BANKS], offsets[TZ_RESOURCE_BANKS];
} TzResource;

typedef enum {
    TZ_RES_OK, TZ_RES_FORMAT, TZ_RES_VERSION, TZ_RES_CRC,
    TZ_RES_CAPACITY, TZ_RES_CODE
} TzResourceResult;

/* Query the linked VM, including builds without libm. */
uint8_t tz_resource_instruction_version(void);

/* The image must stay immutable and the separate state buffer must remain
 * writable for the lifetime of the VM. Failed loads leave both VM and RAM intact. */
TzResourceResult tz_resource_load(TzResource *vm, const uint8_t *image, size_t size,
                                  uint8_t di_count, uint8_t do_count,
                                  uint8_t *state, size_t capacity);
void tz_resource_reset(TzResource *vm);
/* Checkpoint after a successful scan only. Zero means no record was produced.
 * Warm start validates before resetting. On rejection the VM remains untouched. */
size_t tz_resource_checkpoint(const TzResource *vm, uint8_t *record, size_t capacity);
bool tz_resource_warm_start(TzResource *vm, const uint8_t *record, size_t size);
bool tz_resource_scan(TzResource *vm, uint32_t logical_ms, uint8_t inputs, uint8_t *outputs);

#endif
