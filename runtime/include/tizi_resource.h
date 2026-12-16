#ifndef TIZI_RESOURCE_H
#define TIZI_RESOURCE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TZ_RESOURCE_MAGIC "TZRS"
#define TZ_RESOURCE_FORMAT 1u
#define TZ_PORTABLE_INSTRUCTION_VERSION 16u
#define TZ_RESOURCE_HEADER 20u
/* Format ceilings. Device budgets are independent and can be smaller. */
#define TZ_RESOURCE_LEGACY_IMAGE 4096u
#define TZ_RESOURCE_LEGACY_STATE 134u
#define TZ_RESOURCE_MAX_IMAGE 65536u
#define TZ_RESOURCE_MAX_STATE 8192u
#define TZ_RESOURCE_MAX_TIMERS 32u
#define TZ_RESOURCE_MAX_COUNTERS 128u
#define TZ_RESOURCE_MAX_EDGES 128u

#define TZ_RETAIN_DESCRIPTOR 24u
#define TZ_RESOURCE_LEGACY_BANKS 11u
#define TZ_RESOURCE_BANKS 15u
#define TZ_RETAIN_EXTENDED (TZ_RETAIN_DESCRIPTOR + 4u)
#define TZ_RETAIN_HIGH_MASKS (31u * (1u + TZ_RESOURCE_LEGACY_BANKS))
#define TZ_RETAIN_WIDE_MASKS (TZ_RETAIN_HIGH_MASKS + 128u)
#define TZ_RETAIN_MAX (8u + TZ_RETAIN_EXTENDED + TZ_RETAIN_WIDE_MASKS + TZ_RESOURCE_MAX_STATE)

enum { TZ_VM_OK, TZ_VM_DIV_ZERO, TZ_VM_OVERFLOW, TZ_VM_MUX_RANGE, TZ_VM_SQRT_DOMAIN, TZ_VM_SHIFT_RANGE,
       TZ_VM_BUDGET, TZ_VM_TIMEOUT, TZ_VM_ZERO_STEP, TZ_VM_CLOCK, TZ_VM_WATCHDOG };

#define TZ_SCAN_BUDGET 100000u
#define TZ_SCAN_TIMEOUT_US 50000u
typedef struct {
    uint32_t instructions; /* zero selects the default */
    uint32_t timeout_us;   /* nonzero requires a monotonic microsecond clock */
    uint64_t (*now_us)(void *);
    void *context;
} TzScanLimits;

static inline bool tz_resource_fault_detail(uint8_t fault)
{
    return fault == TZ_VM_MUX_RANGE || fault == TZ_VM_SHIFT_RANGE;
}

/* Debug addresses are typed slots, never arbitrary state offsets. Banks 0..14
 * follow slot_counts. A force overlays reads without changing retained RAM. */
enum { TZ_EDIT_M = 15, TZ_EDIT_I, TZ_EDIT_Q, TZ_FORCE_MAX = 16 };
enum { TZ_WRITE_ONCE = 1, TZ_FORCE, TZ_RELEASE };
typedef struct {
    uint8_t bank, index, value[8];
} TzOverride;
typedef struct {
    unsigned count;
    TzOverride entries[TZ_FORCE_MAX];
} TzForces;

/* Host-owned, immutable for the loaded resource lifetime. The v17 ABI
 * takes BOOL and TIME (ms), returns BOOL, and owns one private state slice. */
/* Per-VM process image, owned by the host. Only publish output after a
 * complete, successful scan. A paused instruction keeps its original input. */
#define TZ_IO_WORDS 16u
typedef struct {
    uint16_t input[TZ_IO_WORDS], output[TZ_IO_WORDS];
} TzDeviceIO;
enum { TZ_FW_BOOL = 1, TZ_FW_TIME = 2, TZ_FW_MAX = 32, TZ_FW_DESCRIPTOR = 8 };
typedef struct {
    uint16_t id;
    const char *name;
    uint8_t version, input_type, preset_type, output_type, state_bytes;
    bool (*call)(uint8_t *state, bool input, uint32_t preset_ms, uint32_t now_ms);
    uint64_t pin_types;
    void (*typed)(uint8_t *state, const uint64_t *inputs, uint64_t *outputs, uint32_t now_ms);
    void (*device)(TzDeviceIO *io, uint8_t *state, const uint64_t *inputs,
                   uint64_t *outputs, uint32_t now_ms);
} TzFirmwareBlock;
typedef struct TzFirmwareRegistry {
    const TzFirmwareBlock *blocks;
    size_t count;
} TzFirmwareRegistry;
typedef struct {
    const char *name;
    uint16_t id;
    uint8_t version;
} TzFirmwareError;
const TzFirmwareRegistry *tz_firmware_default(void);

#define TZ_TASK_MAX 64u
typedef struct {
    uint64_t count, total_us, min_us, max_us, last_us, jitter_us, overruns;
} TzTiming;

typedef struct TzProfile {
    TzTiming scan, tasks[TZ_TASK_MAX];
    uint64_t entered_us;
    int active;
    unsigned next;
} TzProfile;

typedef struct {
    const uint8_t *build_id, *task_table;
    uint8_t task_count;
    struct TzProfile *profile;
    TzDeviceIO *device_io;
    bool (*rtc_ms)(void *context, uint64_t *utc_ms);
    void *rtc_context;
    const TzFirmwareRegistry *registry;
    const uint8_t *firmware; /* instance count followed by validated descriptors */
    TzForces *forces; /* optional caller-owned table, zero-initialized after load */
    const uint8_t *code;
    const uint8_t *retain; /* NULL unless the image selects RETAIN slots */
    const uint8_t *extra_masks;
    size_t code_size;
    uint8_t *state;
    uint16_t period_ms, state_size, fault_pc;
    int32_t fault_index;
    uint8_t fault, fault_count;
    uint8_t initial_memory, inputs, outputs, timers;
    uint8_t counters, retain_size, memory_bits, edges;
    uint16_t initial_offset, mask_size, offsets[TZ_RESOURCE_BANKS];
    uint8_t slot_counts[TZ_RESOURCE_BANKS];
} TzResource;

/* Optional host debugger. Zero on load, reset and session release.
 * The suspended scan owns its input sample and uncommitted state. */
enum { TZ_HALT_NONE, TZ_HALT_BREAK, TZ_HALT_STEP, TZ_HALT_CONDITION };
enum { TZ_EXEC_QUERY, TZ_EXEC_CONDITION, TZ_EXEC_POINTS, TZ_EXEC_STEP,
       TZ_EXEC_WHEN, TZ_EXEC_DETAILS, TZ_POINT_MAX = 16 };
typedef struct {
    TzOverride value;
    uint8_t comparison; /* zero disables, otherwise wire comparator + 1 */
} TzPredicate;
typedef struct {
    uint8_t working[TZ_RESOURCE_MAX_STATE];
    uint64_t wide, elapsed_us;
    uint32_t remaining, logical_ms;
    int32_t acc;
    uint16_t pc, points[TZ_POINT_MAX];
    uint8_t count, inputs, reason;
    TzPredicate after_scan, before_instruction;
    uint16_t conditional[TZ_POINT_MAX];
    uint8_t conditional_count;
    bool single;
} TzExecution;

static inline bool tz_execution_pending(const TzExecution *e)
{
    return e->reason == TZ_HALT_BREAK || e->reason == TZ_HALT_STEP;
}

bool tz_execution_configure(const TzResource *vm, TzExecution *e,
                            const uint8_t *request, size_t size);
bool tz_resource_execute(TzResource *vm, uint32_t logical_ms, uint8_t inputs,
                         uint8_t *outputs, const TzScanLimits *limits, TzExecution *e);

typedef enum {
    TZ_RES_OK, TZ_RES_FORMAT, TZ_RES_VERSION, TZ_RES_CRC,
    TZ_RES_CAPACITY, TZ_RES_CODE, TZ_RES_FIRMWARE
} TzResourceResult;

/* Query the linked VM, including builds without libm. */
uint8_t tz_resource_instruction_version(void);

/* The image must stay immutable and the separate state buffer must remain
 * writable for the lifetime of the VM. Failed loads leave both VM and RAM intact. */
TzResourceResult tz_resource_load(TzResource *vm, const uint8_t *image, size_t size,
                                  uint8_t di_count, uint8_t do_count,
                                  uint8_t *state, size_t capacity);
/* An empty registry permits only portable instructions. A rejected
 * dependency leaves the previous resource and state buffer untouched. */
TzResourceResult tz_resource_load_bound(TzResource *vm, const uint8_t *image, size_t size,
                                        uint8_t di_count, uint8_t do_count,
                                        uint8_t *state, size_t capacity,
                                        const TzFirmwareRegistry *registry, TzFirmwareError *missing);
void tz_resource_reset(TzResource *vm);
/* Restart between scans. HOT preserves committed RAM, never a suspended scan. */
typedef enum { TZ_COLD_START, TZ_WARM_START, TZ_HOT_START } TzStartMode;
/* Sorted rows contain a 128-bit variable identity, bank and slot. */
bool tz_migrate_slots(TzResource *dest, const uint8_t *rows, size_t count,
                      const TzResource *src, const uint8_t *old, size_t previous, uint16_t *copied);
bool tz_resource_restart(TzResource *vm, TzExecution *execution, TzStartMode mode,
                         const uint8_t *record, size_t size);
/* Request is action, bank, index, then the exact little-endian value (none for release).
 * Reply is the active list of (bank,index) pairs. Call only between scans. */
bool tz_resource_edit(TzResource *vm, const uint8_t *request, size_t size,
                      uint8_t reply[2 * TZ_FORCE_MAX], uint16_t *length);
void tz_resource_clear_forces(TzResource *vm);
uint8_t tz_resource_debug_bits(const TzResource *vm, unsigned bank, uint8_t bits);
void tz_resource_debug_state(const TzResource *vm, unsigned offset, uint8_t *dst, unsigned size);
/* Checkpoint after a successful scan only. Zero means no record was produced.
 * Warm start validates before resetting. On rejection the VM remains untouched. */
size_t tz_resource_checkpoint(const TzResource *vm, uint8_t *record, size_t capacity);
bool tz_resource_warm_start(TzResource *vm, const uint8_t *record, size_t size);
/* Every scan has a finite instruction budget, even without a platform clock.
 * On fault the output argument is unchanged and reset is required. */
bool tz_resource_scan_limited(TzResource *vm, uint32_t logical_ms, uint8_t inputs,
                              uint8_t *outputs, const TzScanLimits *limits);
bool tz_resource_scan(TzResource *vm, uint32_t logical_ms, uint8_t inputs, uint8_t *outputs);

#endif
