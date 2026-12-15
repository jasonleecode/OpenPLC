#ifndef TIZI_DEPLOYMENT_H
#define TIZI_DEPLOYMENT_H
#include "host.h"
#include "tizi_resource.h"

typedef struct TzPackage {
    uint8_t *data, *image, *rows;
    uint32_t size, length, count, source;
    uint8_t state[TZ_RESOURCE_MAX_STATE];
    TzResource vm;
} TzPackage;

bool tz_package_open(TzPackage *, const char *);
bool tz_publish(TzHost *, const char *, uint8_t mode, bool rollback, TzPackage *old);
bool tz_capture_state(TzHost *, TzPackage *);
uint8_t tz_deployment(void *, const TzMessage *, TzMessage *);
void tz_log_fault(void *, uint64_t, uint64_t);
#endif
