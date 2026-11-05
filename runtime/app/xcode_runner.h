#pragma once
#include "../include/tizi_abi.h"
#include <stddef.h>

/* The caller supplies immutable image bytes; the runner owns a writable copy.
 * Configure XCODE_HEAP_SIZE / XCODE_STACK_SIZE for the actual target budget. */
bool xcode_runner_load(const uint8_t *image, size_t size, const SystemAPI_t *api);
bool xcode_runner_period(uint32_t *milliseconds);
bool xcode_runner_loop(uint32_t tick_ms);
void xcode_runner_shutdown(void);
const char *xcode_runner_error(void);

/* Optional SmartSim exports. Ordinary downloadable modules need not expose these. */
bool xcode_debug_metadata(uint32_t *count, uint32_t *interval_ms);
bool xcode_debug_info(uint32_t index, char *name, size_t capacity, uint32_t *type, uint32_t *io);
bool xcode_debug_read(uint32_t index, double *value);
bool xcode_debug_write(uint32_t index, double value);

bool xcode_debug_read_text(uint32_t index,char *text,size_t capacity);
bool xcode_debug_write_text(uint32_t index,const char *text,bool force,bool *accepted);
bool xcode_debug_release(uint32_t index);

bool xcode_runner_ready(void);
bool xcode_debug_request(uint8_t op,uint16_t index,uint8_t *buffer,uint16_t *length);
