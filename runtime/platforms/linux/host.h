#ifndef TIZI_HOST_H
#define TIZI_HOST_H
#include "tizi_runtime.h"
#include "tizi_resource.h"
#include <sys/types.h>
#include <limits.h>
typedef struct {
    pid_t worker;
    bool restored;
    int rpc;
    uint8_t mode, inputs, outputs;
    TzDeviceIO io;
    const uint8_t *input_sequence;
    uint8_t halt_reason;
    size_t input_count, input_index;
    uint32_t period;
    unsigned watchdog_ms;
    uint64_t task_timeouts, scan_timeouts, rpc_timeouts;
    char store[PATH_MAX - 64], staging[PATH_MAX], loaded[PATH_MAX];
    int upload;
    uint8_t upload_mode;
    uint32_t upload_size, read_size;
    uint8_t read_slot;
    uint16_t migrated;
    struct TzPackage *migration;
} TzHost;
uint64_t tz_host_now(void*);
void tz_host_init(TzHost*, const char *store, unsigned watchdog_ms);
void tz_host_close(TzHost*);
bool tz_host_load(TzHost*, const char *path, uint8_t mode);
TzEngine tz_host_engine(TzHost*);
TzPlatform tz_host_platform(TzHost*, const char *token, bool stop_on_disconnect);
#endif
