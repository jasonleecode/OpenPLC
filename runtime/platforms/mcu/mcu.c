#include "tizi_mcu.h"

void tz_mcu_stop(TzMcu *c)
{
    c->running = false;
    c->outputs = 0;
    c->metrics.consecutive = false;
}

TzResourceResult tz_mcu_load(TzMcu *c, const uint8_t *image, size_t size, uint8_t di,
                             uint8_t dout, TzScanLimits limits)
{
    tz_mcu_stop(c);
    if (!limits.now_us) return TZ_RES_FORMAT;
    TzResourceResult result = tz_resource_load(&c->vm, image, size, di, dout,
                                               c->state, sizeof c->state);
    if (result == TZ_RES_OK) {
        c->limits = limits;
        c->metrics = (TzMetrics){0};
    }
    return result;
}

bool tz_mcu_start(TzMcu *c)
{
    if (!c->vm.code || c->running) return false;
    tz_resource_reset(&c->vm);
    c->logical_ms = 0;
    c->next_us = c->previous_us = c->limits.now_us(c->limits.context);
    c->running = true;
    return true;
}

TzMcuResult tz_mcu_poll(TzMcu *c, uint8_t inputs)
{
    if (!c->running) return TZ_MCU_IDLE;
    uint64_t start = c->limits.now_us(c->limits.context);
    if (start < c->previous_us) {
        c->vm.fault = TZ_VM_CLOCK;
        tz_mcu_stop(c);
        return TZ_MCU_FAULT;
    }
    c->previous_us = start;
    if (start < c->next_us) return TZ_MCU_IDLE;
    uint32_t period = c->vm.period_ms * 1000u;
    uint64_t late = (start - c->next_us) / period;
    c->next_us += (late + 1) * period;
    uint8_t output = 0;
    c->logical_ms += (uint32_t)late * c->vm.period_ms;
    bool ok = tz_resource_scan_limited(&c->vm, c->logical_ms, inputs, &output, &c->limits);
    c->logical_ms += c->vm.period_ms;
    uint64_t end = c->limits.now_us(c->limits.context);
    c->previous_us = end;
    if (end < start) c->vm.fault = TZ_VM_CLOCK;
    else if (c->limits.timeout_us && end - start >= c->limits.timeout_us && ok)
        c->vm.fault = TZ_VM_TIMEOUT;
    tz_measure(&c->metrics, start, end >= start ? end - start : 0, period, late,
               c->vm.fault == TZ_VM_TIMEOUT);
    if (!ok || c->vm.fault) {
        tz_mcu_stop(c);
        return TZ_MCU_FAULT;
    }
    c->outputs = output;
    return TZ_MCU_SCANNED;
}
