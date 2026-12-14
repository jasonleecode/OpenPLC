#include "tizi_runtime.h"
#include <assert.h>
#include <stdio.h>
static uint64_t clock_us;
static uint32_t value;
static bool forced, fail_scan;
static int off_count, writes;
static uint8_t mode_value = 1;
static uint64_t time_now(void*c)
{
    (void)c;
    return clock_us;
}
static uint8_t mode(void*c)
{
    (void)c;
    return mode_value;
}
static uint32_t period(void*c)
{
    (void)c;
    return 10;
}
static bool reset(void*c)
{
    (void)c;
    value = 0;
    return true;
}
static bool scan(void*c, uint64_t ms)
{
    (void)c;
    (void)ms;
    if (!forced) value++;
    return !fail_scan;
}
static bool debug(void*c, uint8_t op, uint16_t i, uint8_t*b, uint16_t*n)
{
    (void)c;
    if (op == 0x29) {
        forced = false;
        return true;
    }
    if (op == 0x27) return true;
    if (op == 0x28) return false;
    if (i) return false;
    if (op == 0x21) {
        b[0] = forced;
        tz_p32(b + 1, value);
        *n = 5;
        return true;
    }
    if (op == 0x23 && *n == 4) {
        value = tz_u32(b);
        forced = true;
        *n = 0;
        return true;
    }
    return false;
}
static void off(void*c)
{
    (void)c;
    off_count++;
}
static void io(void*c, uint8_t*a, uint8_t*b)
{
    (void)c;
    *a = *b = 0;
}
static bool begin(void*c, uint8_t m, uint32_t size)
{
    (void)c;
    return m == 1 && size <= 4096;
}
static bool write_data(void*c, uint32_t offset, const uint8_t*b, uint16_t n)
{
    (void)c;
    (void)offset;
    (void)b;
    (void)n;
    writes++;
    return true;
}
static bool commit(void*c, uint32_t crc)
{
    (void)c;
    (void)crc;
    return true;
}
static void abort_data(void*c)
{
    (void)c;
}
static TzRuntime runtime;
static TzMessage q, a;
static void send(uint8_t cmd)
{
    q.command = cmd;
    q.sequence++;
    tz_runtime_request(&runtime, 7, &q, &a);
}
int main(void)
{
    /* Header corruption, escaping, truncation, oversize and timeout/resynchronization. */
    TzMessage packet = {
        0
    }, parsed;
    TzParser parser = {
        0
    };
    uint8_t wire[TZ_ENCODED_MAX];
    packet.command = 0x7e;
    packet.sequence = 9;
    packet.session = 0x7d;
    packet.length = 272;
    memset(packet.data, 0x7e, 272);
    size_t count = tz_encode(&packet, wire);
    int valid = 0;
    for (size_t i = 0; i < count; i++) valid += tz_feed(&parser, wire[i], 1, &parsed) == 1;
    assert(valid == 1 && parsed.length == 272 && parsed.session == 0x7d);
    wire[3] ^= 1;
    valid = 0;
    for (size_t i = 0; i < count; i++) valid += tz_feed(&parser, wire[i], 2, &parsed) == 1;
    assert(valid == 0);
    wire[3] ^= 1;
    for (size_t i = 0; i < count / 2; i++) tz_feed(&parser, wire[i], 3, &parsed);
    for (size_t i = count / 2; i < count; i++) assert(tz_feed(&parser, wire[i], 300, &parsed) != 1);
    tz_feed(&parser, 0x7e, 301, &parsed);
    for (unsigned i = 0; i < TZ_RAW_MAX + 9; i++) tz_feed(&parser, 1, 301, &parsed);
    valid = 0;
    for (size_t i = 0; i < count; i++) valid += tz_feed(&parser, wire[i], 302, &parsed) == 1;
    assert(valid == 1);
    TzEngine e = {
        NULL, mode, period, reset, scan, debug, NULL
    };
    TzPlatform p = {
        NULL, time_now, off, io, begin, write_data, commit, abort_data, 1, 4, 4, 4096, true, 1, "secret", {0}
    };
    tz_runtime_init(&runtime, e, p, 123);
    send(TZ_HELLO);
    assert(a.status == TZ_DENIED);
    q.length = 6;
    memcpy(q.data, "secret", 6);
    send(TZ_HELLO);
    assert(a.status == 0 && a.session);
    q.session = a.session;
    q.length = 9;
    q.data[0] = TZ_MODE_UCODE;
    tz_p32(q.data + 1, 43);
    send(TZ_DOWNLOAD_BEGIN);
    assert(a.status == TZ_UNSUPPORTED && runtime.state == TZ_STOPPED && !writes);
    q.length = 0;
    send(0x13);
    assert(a.status == TZ_OK && a.length == 16 && !(a.data[5] & TZ_CAP_UCODE_LIMITS));
    send(TZ_UCODE_LIMITS);
    assert(a.status == TZ_UNSUPPORTED);
    TzMessage other = q, reply;
    other.command = TZ_HELLO;
    other.session = 0;
    other.length = 6;
    memcpy(other.data, "secret", 6);
    tz_runtime_request(&runtime, 8, &other, &reply);
    assert(reply.status == TZ_BUSY);
    q.length = 1;
    q.data[0] = 1;
    send(0x25);
    assert(a.status == 0 && value == 1 && runtime.tick == 1 && runtime.state == TZ_PAUSED);
    tz_runtime_request(&runtime, 7, &q, &a);
    assert(a.status == 0 && value == 1);
    q.data[0] = 0;
    tz_runtime_request(&runtime, 7, &q, &a);
    assert(a.status == TZ_SEQUENCE);
    q.data[0] = 1;
    send(0x11);
    clock_us = 35000;
    tz_runtime_poll(&runtime);
    assert(value == 2 && runtime.logical_ms == 40 && runtime.overruns == 2);
    q.data[0] = 2;
    send(0x11);
    uint64_t frozen = runtime.logical_ms;
    clock_us += 100000;
    tz_runtime_poll(&runtime);
    assert(runtime.state == TZ_PAUSED && runtime.logical_ms == frozen);
    q.length = 2;
    tz_p16(q.data, 0);
    send(TZ_SNAPSHOT);
    assert(a.status == 0 && tz_u32(a.data) == 11);
    uint64_t sample = tz_u64(a.data + 4);
    q.length = 1;
    q.data[0] = 1;
    send(0x25);
    q.length = 4;
    tz_p32(q.data, 0);
    send(TZ_SNAPSHOT_READ);
    assert(a.status == 0 && tz_u32(a.data + 7) == 2 && runtime.tick == sample + 1);
    q.length = 6;
    tz_p16(q.data, 0);
    tz_p32(q.data + 2, 42);
    send(0x23);
    assert(forced);
    clock_us += (TZ_LEASE_MS + 1) * 1000;
    tz_runtime_poll(&runtime);
    assert(!forced && runtime.session == 0 && runtime.state == TZ_STOPPED);
    send(0x10);
    assert(a.status == TZ_SESSION);
    q.session = 0;
    q.length = 6;
    memcpy(q.data, "secret", 6);
    send(TZ_HELLO);
    assert(a.status == 0);
    q.session = a.session;
    q.length = 9;
    q.data[0] = 1;
    tz_p32(q.data + 1, 3);
    tz_p32(q.data + 5, tz_crc((uint8_t*)"abc", 3));
    send(TZ_DOWNLOAD_BEGIN);
    assert(a.status == 0 && runtime.state == TZ_DOWNLOADING);
    q.length = 7;
    tz_p32(q.data, 1);
    memcpy(q.data + 4, "abc", 3);
    send(TZ_DOWNLOAD_WRITE);
    assert(a.status == TZ_INVALID);
    tz_p32(q.data, 0);
    send(TZ_DOWNLOAD_WRITE);
    assert(a.status == 0 && writes == 1);
    tz_runtime_request(&runtime, 7, &q, &a);
    assert(a.status == 0 && writes == 1);
    q.length = 0;
    send(TZ_DOWNLOAD_COMMIT);
    assert(a.status == 0 && runtime.state == TZ_STOPPED);
    fail_scan = true;
    q.length = 1;
    q.data[0] = 1;
    send(0x25);
    assert(a.status == TZ_FAULT && runtime.state == TZ_ERROR && off_count);
    send(0x11);
    assert(a.status == TZ_FAULT);
    q.data[0]=0;send(0x11);assert(runtime.state==TZ_ERROR);
    tz_runtime_disconnect(&runtime,7);assert(runtime.state==TZ_ERROR);
    q.session=0;q.length=6;memcpy(q.data,"secret",6);send(TZ_HELLO);assert(a.status==0);q.session=a.session;q.length=1;
    fail_scan = false;
    q.data[0] = 0;
    send(0x25);
    assert(a.status == 0 && runtime.fault == 0);
    tz_runtime_disconnect(&runtime, 7);
    assert(!runtime.session);
    /* A compact target may reserve part of its program partition. */
    p.modes |= TZ_MODE_UCODE;
    p.ucode.max_version = 6;
    p.ucode.image_bytes = 3840;
    p.ucode.state_bytes = 72;
    tz_runtime_init(&runtime, e, p, 123);
    q.session = 0;
    q.length = 6;
    memcpy(q.data, "secret", 6);
    send(TZ_HELLO);
    assert(a.status == TZ_OK && a.length == 16 && a.data[0] == (1 | TZ_MODE_UCODE));
    q.session = a.session;
    q.length = 0;
    send(0x13);
    assert(a.status == TZ_OK && a.length == 16 && (a.data[5] & TZ_CAP_UCODE_LIMITS));
    send(TZ_UCODE_LIMITS);
    assert(a.status == TZ_OK && a.length == 12 && a.data[0] == 1 && a.data[1] == 1);
    assert(a.data[2] == 1 && a.data[3] == 6 && tz_u32(a.data+4) == 3840 && tz_u32(a.data+8) == 72);
    q.length = 9;
    q.data[0] = TZ_MODE_UCODE;
    tz_p32(q.data+1, 3841);
    int before = off_count;
    send(TZ_DOWNLOAD_BEGIN);
    assert(a.status == TZ_LIMIT && runtime.state == TZ_STOPPED && off_count == before);
    p.image_limit = 2048;
    p.ucode.state_bytes = 4096;
    tz_runtime_init(&runtime, e, p, 123);
    assert(runtime.platform.ucode.image_bytes == 2048 && runtime.platform.ucode.state_bytes == 134);
    puts("Runtime core: framing, sessions, replay, scheduling, snapshots, download and fault recovery passed");
}
