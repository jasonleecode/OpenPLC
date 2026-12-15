#ifndef TIZI_RUNTIME_H
#define TIZI_RUNTIME_H
#include "tizi_wire.h"
#include <stdbool.h>
#ifndef TZ_SNAPSHOT_BYTES
#define TZ_SNAPSHOT_BYTES 65536u
#endif
#define TZ_LEASE_MS 5000u
/* Backend owns code/memory. All callbacks execute at scan boundaries on the runtime thread. */
typedef struct {
    void *context;
    uint8_t (*mode)(void*); /* 0=unloaded, 1=NCC, 2=XCODE, 8=UCODE */
    uint32_t (*period_ms)(void*);
    bool (*reset)(void*);
    bool (*scan)(void*, uint64_t logical_ms);
    bool (*debug)(void*, uint8_t, uint16_t, uint8_t*, uint16_t*);
    bool (*healthy)(void*); /* Optional: distinguish a failed engine from a rejected debug operation. */
} TzEngine;
typedef struct {
    void *context;
    uint64_t (*now_us)(void*);
    void (*outputs_off)(void*);
    void (*read_io)(void*, uint8_t *di, uint8_t *dout);
    bool (*download_begin)(void*, uint8_t mode, uint32_t size);
    bool (*download_write)(void*, uint32_t offset, const uint8_t*, uint16_t size);
    bool (*download_commit)(void*, uint32_t crc);
    void (*download_abort)(void*);
    uint8_t modes, di_count, do_count;
    uint32_t image_limit;
    bool stop_on_disconnect;
    uint8_t native_format; /* 1=host ELF module, 2=ARM UserLogic ABI v2 */
    const char *access_token; /* Provision over a trusted channel; not transport encryption. */
    struct {
        uint8_t max_version;
        uint32_t image_bytes, state_bytes;
#ifdef TIZI_WITH_UCODE
        const struct TzFirmwareRegistry *firmware;
        uint8_t (*service)(void*, const TzMessage*, TzMessage*);
        void (*record_fault)(void*, uint64_t tick, uint64_t logical_ms);
#endif
    } ucode; /* Usable budgets after platform reservations. Zero for non-UCODE targets. */
} TzPlatform;
typedef struct {
    TzEngine engine;
    TzPlatform platform;
    uint8_t state;
    uint16_t fault;
    uint32_t period_ms, scan_us, overruns;
    uint64_t tick, logical_ms, next_us;
#ifdef TIZI_WITH_UCODE
    uint64_t pending_ms;
#endif
    uint32_t session, owner, last_seen_ms, session_counter, last_sequence, last_request_crc;
    TzMessage cached;
    uint32_t image_size, image_offset, image_crc, image_expected_crc;
    uint8_t snapshot[TZ_SNAPSHOT_BYTES];
    uint32_t snapshot_length;
} TzRuntime;
void tz_runtime_init(TzRuntime*, TzEngine, TzPlatform, uint32_t seed);
void tz_runtime_poll(TzRuntime*);
void tz_runtime_disconnect(TzRuntime*, uint32_t channel);
void tz_runtime_request(TzRuntime*, uint32_t channel, const TzMessage*, TzMessage*);
#endif
