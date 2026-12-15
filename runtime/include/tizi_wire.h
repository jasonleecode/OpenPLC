#ifndef TIZI_WIRE_H
#define TIZI_WIRE_H
/* Protocol v2: escaped 7e-delimited frames. CRC32 covers the entire header and payload. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define TZ_DEPLOY_LIMIT (2u * 1024u * 1024u)
#define TZ_PAYLOAD 272u
#define TZ_HEADER 14u
#define TZ_RAW_MAX (TZ_HEADER + TZ_PAYLOAD + 4u)
#define TZ_ENCODED_MAX (TZ_RAW_MAX * 2u + 2u)
#define TZ_REPLY 1u
/* Bit 2 is reserved for the wide verify flag in CAPABILITIES. */
#define TZ_MODE_UCODE 0x08u
#define TZ_CAP_UCODE_LIMITS 0x10u /* CAPABILITIES only, not a mode bit */
#define TZ_UCODE_LIMITS_SCHEMA 1u
#define TZ_UCODE_LIMITS_SIZE 12u
#define TZ_DEBUG_UCODE_FRAME 0x04u /* DEBUG_INFO, only with UCODE + EXEC */
#define TZ_DEBUG_UCODE 0x10u /* DEBUG_INFO: Resource v1 snapshot */
#define TZ_DEBUG_UCODE_FAULT 0x20u
#define TZ_DEBUG_UCODE_EDIT 0x40u
#define TZ_DEBUG_UCODE_EXEC 0x80u
#define TZ_UCODE_HEADER 52u /* tick, ns, external Q, SHA-256, sampled I, prior Q/M */
#define TZ_MODE_RESOURCE TZ_MODE_UCODE /* Compatibility with older clients. */
enum {
    TZ_STOPPED, TZ_RUNNING, TZ_PAUSED, TZ_ERROR, TZ_EMPTY, TZ_DOWNLOADING
};
enum {
    TZ_OK, TZ_INVALID, TZ_UNSUPPORTED, TZ_NO_PROGRAM, TZ_BUSY, TZ_SESSION,
    TZ_DENIED, TZ_IO, TZ_IMAGE, TZ_FAULT, TZ_LIMIT, TZ_SEQUENCE, TZ_TIMEOUT
};
enum {
    TZ_HELLO=0x30, TZ_CLOSE=0x31, TZ_SNAPSHOT=0x32, TZ_SNAPSHOT_READ=0x33,
    TZ_UCODE_SNAPSHOT=0x34, TZ_UCODE_FAULT=0x35, TZ_UCODE_LIMITS=0x36, TZ_UCODE_CAPTURE=0x37, TZ_UCODE_EDIT=0x38, TZ_UCODE_DEBUG=0x39,
    TZ_UCODE_FRAME=0x3a, TZ_UCODE_FIRMWARE=0x3b, TZ_UCODE_TIMING=0x3c,
    TZ_DEPLOY_INFO=0x44, TZ_DEPLOY_READ=0x45, TZ_DEPLOY_BEGIN=0x46, TZ_DEPLOY_WRITE=0x47,
    TZ_DEPLOY_COMMIT=0x48, TZ_DEPLOY_ROLLBACK=0x49, TZ_DEPLOY_HISTORY=0x4a,
    TZ_DOWNLOAD_BEGIN=0x40, TZ_DOWNLOAD_WRITE=0x41, TZ_DOWNLOAD_COMMIT=0x42, TZ_DOWNLOAD_ABORT=0x43
};
typedef struct {
    uint8_t command, status, flags;
    uint32_t sequence, session;
    uint16_t length;
    uint8_t data[TZ_PAYLOAD];
} TzMessage;
typedef struct {
    uint8_t bytes[TZ_RAW_MAX];
    uint16_t used;
    uint8_t active, escaped;
    uint32_t last_ms;
} TzParser;
static inline uint16_t tz_u16(const uint8_t*p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t tz_u32(const uint8_t*p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t tz_u64(const uint8_t*p)
{
    return tz_u32(p) | ((uint64_t)tz_u32(p + 4) << 32);
}
static inline void tz_p16(uint8_t*p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static inline void tz_p32(uint8_t*p, uint32_t v)
{
    for (unsigned i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static inline void tz_p64(uint8_t*p, uint64_t v)
{
    tz_p32(p, (uint32_t)v);
    tz_p32(p + 4, (uint32_t)(v >> 32));
}
static inline uint32_t tz_crc_update(uint32_t c, const uint8_t*p, size_t n)
{
    while (n--) {
        c ^= *p++;
        for (unsigned j = 0; j < 8; j++) c = (c >> 1) ^ ((0u - (c & 1u)) & 0xedb88320u);
    }
    return c;
}
static inline uint32_t tz_crc(const uint8_t*p, size_t n)
{
    return ~tz_crc_update(~0u, p, n);
}
static inline size_t tz_encode(const TzMessage*m, uint8_t*out)
{
    if (m->length > TZ_PAYLOAD) return 0;
    uint8_t raw[TZ_RAW_MAX];
    raw[0] = 2;
    raw[1] = m->flags;
    raw[2] = m->command;
    raw[3] = m->status;
    tz_p32(raw + 4, m->sequence);
    tz_p32(raw + 8, m->session);
    tz_p16(raw + 12, m->length);
    memcpy(raw + 14, m->data, m->length);
    size_t n = TZ_HEADER + m->length;
    tz_p32(raw + n, tz_crc(raw, n));
    n += 4;
    size_t j = 0;
    out[j++] = 0x7e;
    for (size_t i = 0; i < n; i++) {
        if (raw[i] == 0x7e || raw[i] == 0x7d) {
            out[j++] = 0x7d;
            out[j++] = raw[i] ^ 0x20;
        }
        else out[j++] = raw[i];
    }
    out[j++] = 0x7e;
    return j;
}
/* Returns 1 for a valid frame, -1 for an invalid frame, otherwise 0. New delimiter resynchronizes. */
static inline int tz_feed(TzParser*p, uint8_t byte, uint32_t now_ms, TzMessage*m)
{
    if (p->active && (uint32_t)(now_ms - p->last_ms) > 250u) {
        p->active = 0;
        p->used = 0;
        p->escaped = 0;
    }
    p->last_ms = now_ms;
    if (byte == 0x7e) {
        int result = 0;
        if (p->active && p->used) {
            const uint8_t*r = p->bytes;
            unsigned n = p->used;
            if (!p->escaped && n >= TZ_HEADER + 4 && r[0] == 2 && r[1] <= 1 && tz_u16(r + 12) <= TZ_PAYLOAD &&
                n == TZ_HEADER + 4 + tz_u16(r + 12) && tz_crc(r, n - 4) == tz_u32(r + n - 4)) {
                m->flags = r[1];
                m->command = r[2];
                m->status = r[3];
                m->sequence = tz_u32(r + 4);
                m->session = tz_u32(r + 8);
                m->length = tz_u16(r + 12);
                memcpy(m->data, r + 14, m->length);
                result = 1;
            }
            else result = -1;
        }
        p->active = 1;
        p->used = 0;
        p->escaped = 0;
        return result;
    }
    if (!p->active) return 0;
    if (!p->escaped && byte == 0x7d) {
        p->escaped = 1;
        return 0;
    }
    if (p->escaped) {
        byte ^= 0x20;
        p->escaped = 0;
    }
    if (p->used >= TZ_RAW_MAX) {
        p->active = 0;
        p->used = 0;
        return -1;
    }
    p->bytes[p->used++] = byte;
    return 0;
}
#endif
