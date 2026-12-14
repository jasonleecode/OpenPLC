#ifndef TIZI_LINUX_RETAIN_H
#define TIZI_LINUX_RETAIN_H
#include "tizi_resource.h"

typedef struct {
    const char *store;
    size_t size;
    uint8_t saved[TZ_RETAIN_MAX];
} TzRetainFile;

bool tz_retain_restore(TzRetainFile *file, TzResource *vm);
bool tz_retain_save(TzRetainFile *file, const TzResource *vm);
bool tz_retain_clear(const char *store);
#endif
