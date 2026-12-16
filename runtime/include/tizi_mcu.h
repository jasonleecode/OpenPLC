#ifndef TIZI_MCU_H
#define TIZI_MCU_H
#include "tizi_metrics.h"
#include "tizi_resource.h"

typedef struct {
    TzResource vm;
    TzScanLimits limits;
    TzMetrics metrics;
    uint64_t next_us, previous_us;
    uint32_t logical_ms;
    uint8_t state[TZ_RESOURCE_LEGACY_STATE], outputs;
    bool running;
} TzMcu;

typedef enum { TZ_MCU_IDLE, TZ_MCU_SCANNED, TZ_MCU_FAULT } TzMcuResult;

/* Zero-initialize once. Keep the image immutable and the controller at a
 * stable address. The board supplies a monotonic 64-bit microsecond clock. */
TzResourceResult tz_mcu_load(TzMcu *, const uint8_t *, size_t, uint8_t di, uint8_t dout,
                             TzScanLimits limits);
bool tz_mcu_start(TzMcu *);
void tz_mcu_stop(TzMcu *);
TzMcuResult tz_mcu_poll(TzMcu *, uint8_t inputs);
#endif
