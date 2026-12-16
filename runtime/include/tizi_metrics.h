#ifndef TIZI_METRICS_H
#define TIZI_METRICS_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef struct {
    uint64_t scans, last_start_us, period_us, max_jitter_us, max_duration_us, missed, timeouts;
    bool consecutive;
} TzMetrics;

/* Call at the end of each periodic scan attempt. Clear consecutive on pause. */
static inline void tz_measure(TzMetrics *m, uint64_t start, uint64_t duration,
                              uint64_t nominal, uint64_t missed, bool timeout)
{
    if (m->consecutive && start >= m->last_start_us) {
        uint64_t period = m->period_us = start - m->last_start_us;
        uint64_t jitter = period > nominal ? period - nominal : nominal - period;
        if (jitter > m->max_jitter_us) m->max_jitter_us = jitter;
    } else m->period_us = 0;
    if (duration > m->max_duration_us) m->max_duration_us = duration;
    m->last_start_us = start;
    m->consecutive = true;
    m->scans++;
    m->missed += missed;
    m->timeouts += timeout;
}

/* Downward-growing stack, painted by startup assembly before entering C.
 * A completely consumed region must be treated as possible overflow. */
static inline size_t tz_stack_used(const volatile uint32_t *low, const volatile uint32_t *high)
{
    while (low != high && *low == 0xa5a5a5a5u) ++low;
    return (uintptr_t)high - (uintptr_t)low;
}
#endif
