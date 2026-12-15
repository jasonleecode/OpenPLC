#include "tizi_runtime.h"
#include "tizi_resource.h"
static uint64_t now(TzRuntime*r)
{
    return r->platform.now_us(r->platform.context);
}
static uint8_t mode(TzRuntime*r)
{
    return r->engine.mode(r->engine.context);
}
static bool debug(TzRuntime*r, uint8_t op, uint16_t i, uint8_t*b, uint16_t*n)
{
    bool ok = mode(r) && r->engine.debug(r->engine.context, op, i, b, n);
    if (!ok && r->engine.healthy && !r->engine.healthy(r->engine.context)) {
        r->fault = TZ_FAULT;
        r->state = TZ_ERROR;
        r->platform.outputs_off(r->platform.context);
    }
    return ok;
}
static void release(TzRuntime*r)
{
    uint8_t b[264];
    uint16_t n = 0;
#ifdef TIZI_WITH_UCODE
    r->pending_ms = 0;
#endif
    debug(r, 0x29, 0, b, &n);
    n = 0;
    debug(r, 0x27, 65535, b, &n);
}
static void stop(TzRuntime*r, uint8_t state)
{
    r->state = state;
    r->platform.outputs_off(r->platform.context);
}
static void expire(TzRuntime*r)
{
    release(r);
    if (r->state == TZ_DOWNLOADING) r->platform.download_abort(r->platform.context);
    if (r->platform.stop_on_disconnect || r->state == TZ_DOWNLOADING) stop(r, r->fault ? TZ_ERROR : mode(r) ? TZ_STOPPED : TZ_EMPTY);
    r->session = 0;
    r->owner = 0;
    r->snapshot_length = 0;
}
void tz_runtime_disconnect(TzRuntime*r, uint32_t channel)
{
    if (r->session && r->owner == channel) expire(r);
}
void tz_runtime_init(TzRuntime*r, TzEngine e, TzPlatform p, uint32_t seed)
{
    memset(r, 0, sizeof *r);
    r->engine = e;
    if (p.modes & TZ_MODE_UCODE) {
        if (p.ucode.image_bytes > p.image_limit) p.ucode.image_bytes = p.image_limit;
        uint32_t image_max = p.ucode.max_version >= 14 ? TZ_RESOURCE_MAX_IMAGE : TZ_RESOURCE_LEGACY_IMAGE;
        uint32_t state_max = p.ucode.max_version >= 14 ? TZ_RESOURCE_MAX_STATE : TZ_RESOURCE_LEGACY_STATE;
        if (p.ucode.image_bytes > image_max) p.ucode.image_bytes = image_max;
        if (p.ucode.state_bytes > state_max) p.ucode.state_bytes = state_max;
        if (!p.ucode.max_version || !p.ucode.image_bytes || !p.ucode.state_bytes)
            p.modes &= (uint8_t)~TZ_MODE_UCODE;
    }
    r->platform = p;
    r->session_counter = seed ? seed : 1;
    r->state = r->fault ? TZ_ERROR : mode(r) ? TZ_STOPPED : TZ_EMPTY;
    r->period_ms = mode(r) ? e.period_ms(e.context) : 10;
    if (!r->period_ms) r->period_ms = 10;
    r->platform.outputs_off(p.context);
}
static bool scan(TzRuntime*r, uint64_t periods)
{
    uint64_t start = now(r);
    uint64_t logical = r->logical_ms + periods * r->period_ms;
#ifdef TIZI_WITH_UCODE
    if (r->pending_ms) logical = r->pending_ms;
#endif
    if (!r->engine.scan(r->engine.context, logical)) {
        r->fault = TZ_FAULT;
        stop(r, TZ_ERROR);
#ifdef TIZI_WITH_UCODE
        if (mode(r) == TZ_MODE_UCODE && r->platform.ucode.record_fault)
            r->platform.ucode.record_fault(r->platform.context, r->tick, logical);
#endif
        return false;
    }
    uint8_t reason = 0;
    uint16_t n = 0;
    bool paused = debug(r, 0x28, 0, &reason, &n);
    if (r->fault) return false;
    if (paused) stop(r, TZ_PAUSED);
#ifdef TIZI_WITH_UCODE
    if (paused && mode(r) == TZ_MODE_UCODE && (reason == TZ_HALT_BREAK || reason == TZ_HALT_STEP)) {
        r->pending_ms = logical;
        return true;
    }
    r->pending_ms = 0;
#endif
    r->logical_ms = logical;
    r->tick++;
    uint64_t duration = now(r) - start;
    r->scan_us = duration > UINT32_MAX ? UINT32_MAX : (uint32_t)duration;
    if (duration > (uint64_t)r->period_ms * 1000) r->overruns++;
    return true;
}
void tz_runtime_poll(TzRuntime*r)
{
    uint64_t t = now(r);
    uint32_t ms = (uint32_t)(t / 1000);
    if (r->session && (uint32_t)(ms - r->last_seen_ms) > TZ_LEASE_MS) expire(r);
    if (r->state != TZ_RUNNING || t < r->next_us) return;
    uint64_t period = (uint64_t)r->period_ms * 1000, late = (t - r->next_us) / period;
    r->overruns += (uint32_t)(late > UINT32_MAX ? UINT32_MAX : late);
    r->next_us += (late + 1) * period;
    scan(r, late + 1);
}
static uint8_t execute(TzRuntime*r, const TzMessage*q, TzMessage*a)
{
    uint8_t *b = a->data;
    uint16_t n = 0;
    const uint8_t *p = q->data;
    unsigned len = q->length;
    if (r->state == TZ_DOWNLOADING && q->command != TZ_DOWNLOAD_WRITE && q->command != TZ_DOWNLOAD_COMMIT &&
        q->command != TZ_DOWNLOAD_ABORT && q->command != TZ_CLOSE && q->command != 0x10 &&
        q->command != 1) return TZ_BUSY;
    switch (q->command) {
    case 1: if (len) return TZ_INVALID;
    memcpy(b, "TiZi Runtime 2", 14);
        a->length = 14;
        return TZ_OK;
    case TZ_CLOSE: if (len) return TZ_INVALID;
    expire(r);
        return TZ_OK;
    case 0x13: if (len) return TZ_INVALID;
    memcpy(b, "TZCP", 4);
        b[4] = 1;
        b[5] = r->platform.modes | 4;
        if (r->platform.modes & TZ_MODE_UCODE) b[5] |= TZ_CAP_UCODE_LIMITS;
        tz_p16(b + 6, 256);
        tz_p32(b + 8, 0);
        tz_p32(b + 12, r->platform.image_limit);
        a->length = 16;
        return TZ_OK;
    case 0x10:
        if (len) return TZ_INVALID;
        b[0] = r->state;
        tz_p32(b + 1, r->scan_us);
        tz_p64(b + 5, r->tick);
        tz_p64(b + 13, r->logical_ms * 1000000);
        tz_p32(b + 21, r->overruns);
        tz_p32(b + 25, r->period_ms);
        tz_p16(b + 29, r->fault);
        a->length = 31;
        return TZ_OK;
    case 0x12: if (len) return TZ_INVALID;
    r->platform.read_io(r->platform.context, b, b + 1);
        a->length = 2;
        return TZ_OK;
    case 0x11:
        if (len != 1 || p[0] > 2) return TZ_INVALID;
        if (!mode(r)) return TZ_NO_PROGRAM;
        if (p[0] == 1) {
            if (r->fault) return TZ_FAULT;
            r->state = TZ_RUNNING;
            r->next_us = now(r) + (uint64_t)r->period_ms * 1000;
        }
        else {
            if (!p[0] && mode(r) == TZ_MODE_UCODE) release(r);
            stop(r, r->fault ? TZ_ERROR : p[0] == 2 ? TZ_PAUSED : TZ_STOPPED);
        }
        return TZ_OK;
    case 0x25:
        if (len != 1 || p[0] > 3) return TZ_INVALID;
        if (!mode(r)) return TZ_NO_PROGRAM;
#ifdef TIZI_WITH_UCODE
        if (p[0] >= 2) {
            if (mode(r) != TZ_MODE_UCODE || r->platform.ucode.max_version < 18) return TZ_UNSUPPORTED;
            if (p[0] == 3 && r->fault) return TZ_FAULT;
            if (!debug(r, 0x25, p[0], b, &n)) return r->fault ? TZ_FAULT : TZ_INVALID;
            stop(r, TZ_STOPPED);
            r->pending_ms = r->fault = 0;
            if (p[0] == 2) {
                r->tick = r->logical_ms = 0;
                r->overruns = r->scan_us = 0;
            }
            return TZ_OK;
        }
#else
        if (p[0] > 1) return TZ_INVALID;
#endif
        if (p[0]) {
            if (r->fault) return TZ_FAULT;
            stop(r, TZ_PAUSED);
            return scan(r, 1) ? TZ_OK : TZ_FAULT;
        }
        release(r);
        stop(r, TZ_STOPPED);
        if (!r->engine.reset(r->engine.context)) {
            r->fault = TZ_FAULT;
            stop(r, TZ_ERROR);
            return TZ_FAULT;
        }
        r->tick = r->logical_ms = 0;
        r->fault = 0;
        r->overruns = 0;
        r->scan_us = 0;
        return TZ_OK;
    case 0x20: if (len) return TZ_INVALID;
    if (!mode(r)) return TZ_NO_PROGRAM;
    if (!debug(r, 0x20, 0, b, &n)) return r->fault ? TZ_FAULT : TZ_UNSUPPORTED;
    a->length = n;
        return TZ_OK;
    case 0x21: case 0x22: case 0x23: case 0x24: case 0x26: case 0x27: case 0x29: {
        if (!mode(r)) return TZ_NO_PROGRAM;
#ifdef TIZI_WITH_UCODE
        if (mode(r) == TZ_MODE_UCODE && (q->command == 0x27 ||
            (q->command == 0x29 && r->pending_ms))) return TZ_INVALID;
#endif
        if (len < 2 || len > 266) return TZ_INVALID;
        if ((q->command == 0x21 || q->command == 0x24 || q->command == 0x26 || q->command == 0x29) &&
            len != 2) return TZ_INVALID;
        n = (uint16_t)(len - 2);
        memcpy(b, p + 2, n);
        if (!debug(r, q->command, tz_u16(p), b, &n)) return r->fault ? TZ_FAULT : TZ_INVALID;
        if (n > 264) return TZ_FAULT;
        a->length = n;
        return TZ_OK;
    }
    case TZ_UCODE_TIMING:
        if (mode(r) != TZ_MODE_UCODE || r->platform.ucode.max_version < 18) return TZ_UNSUPPORTED;
        if (len != 1 || p[0] > TZ_TASK_MAX) return TZ_INVALID;
        if (!debug(r, TZ_UCODE_TIMING, p[0], b, &n) || n != 56) return TZ_INVALID;
        a->length = n;
        return TZ_OK;
    case TZ_UCODE_LIMITS:
        if (len) return TZ_INVALID;
        if (!(r->platform.modes & TZ_MODE_UCODE)) return TZ_UNSUPPORTED;
        b[0] = TZ_UCODE_LIMITS_SCHEMA;
        b[1] = TZ_RESOURCE_FORMAT;
        b[2] = 1;
        b[3] = r->platform.ucode.max_version;
        tz_p32(b + 4, r->platform.ucode.image_bytes);
        tz_p32(b + 8, r->platform.ucode.state_bytes);
        a->length = TZ_UCODE_LIMITS_SIZE;
        return TZ_OK;
#ifdef TIZI_WITH_UCODE
    case TZ_UCODE_FIRMWARE: {
        if (len) return TZ_INVALID;
        if (!(r->platform.modes & TZ_MODE_UCODE) || r->platform.ucode.max_version < 17)
            return TZ_UNSUPPORTED;
        const TzFirmwareRegistry *catalog = r->platform.ucode.firmware;
        if (!catalog) return TZ_OK;
        if (catalog->count > TZ_PAYLOAD / 7) return TZ_LIMIT;
        for (size_t i = 0; i < catalog->count; ++i) {
            const TzFirmwareBlock *block = catalog->blocks + i;
            tz_p16(b, block->id);
            b[2] = block->version;
            b[3] = block->input_type;
            b[4] = block->preset_type;
            b[5] = block->output_type;
            b[6] = block->state_bytes;
            b += 7;
        }
        a->length = (uint16_t)(7 * catalog->count);
        return TZ_OK;
    }
    case TZ_UCODE_DEBUG:
        if (mode(r) != TZ_MODE_UCODE) return TZ_UNSUPPORTED;
        if (r->fault) return TZ_FAULT;
        if (len < 33 || len > 45 + 2 * TZ_POINT_MAX) return TZ_INVALID;
        if (p[32] == TZ_EXEC_STEP && r->state == TZ_RUNNING) return TZ_BUSY;
        memcpy(b, p, len);
        n = (uint16_t)len;
        if (!debug(r, TZ_UCODE_DEBUG, 0, b, &n)) return r->fault ? TZ_FAULT : TZ_INVALID;
        if (p[32] == TZ_EXEC_STEP) {
            stop(r, TZ_PAUSED);
            return scan(r, 1) ? TZ_OK : TZ_FAULT;
        }
        a->length = n;
        return TZ_OK;
#endif
    case TZ_UCODE_EDIT:
        if (mode(r) != TZ_MODE_UCODE) return TZ_UNSUPPORTED;
        if (r->fault) return TZ_FAULT;
        if (len < 35 || len > 43) return TZ_INVALID;
        memcpy(b, p, len);
        n = (uint16_t)len;
        if (!debug(r, TZ_UCODE_EDIT, 0, b, &n)) return r->fault ? TZ_FAULT : TZ_INVALID;
        if (n > 2 * TZ_FORCE_MAX || n % 2) return TZ_FAULT;
        a->length = n;
        return TZ_OK;
    case TZ_UCODE_FAULT:
        if (len || !r->fault) return TZ_INVALID;
        if (mode(r) != TZ_MODE_UCODE || !debug(r, TZ_UCODE_FAULT, 0, b, &n)) return TZ_UNSUPPORTED;
        if (n < 35 || (tz_resource_fault_detail(b[32]) ? (n != 40 || !b[39]) : n != 35))
            return TZ_INVALID;
        a->length = n;
        return TZ_OK;
    case TZ_UCODE_SNAPSHOT: {
        if (len) return TZ_INVALID;
        if (mode(r) != TZ_MODE_UCODE) return TZ_UNSUPPORTED;
        if (r->fault) return TZ_FAULT;
        if (!debug(r, TZ_UCODE_SNAPSHOT, 0, b, &n)) return r->fault ? TZ_FAULT : TZ_UNSUPPORTED;
        if (n < 35 + 4 || n > TZ_PAYLOAD - 17) return TZ_INVALID;
        /* The worker holds the last completed scan. Pause can independently
         * clear external Q without modifying the program's Q image. */
        memmove(b + 17, b, n);
        tz_p64(b, r->tick);
        tz_p64(b + 8, r->logical_ms * 1000000);
        uint8_t di;
        r->platform.read_io(r->platform.context, &di, b + 16);
        if (!r->tick) b[49] = di;
        a->length = 17 + n;
        return TZ_OK;
    }
#ifdef TIZI_WITH_UCODE
    case TZ_UCODE_FRAME:
#endif
    case TZ_UCODE_CAPTURE: {
        const bool frame = q->command == TZ_UCODE_FRAME;
        if (len != (frame ? 34u : 0u)) return TZ_INVALID;
        if (frame) {
            if (r->state != TZ_PAUSED) return TZ_BUSY;
            memcpy(b, p, len);
            n = (uint16_t)len;
        }
        if (mode(r) != TZ_MODE_UCODE) return TZ_UNSUPPORTED;
        if (r->fault) return TZ_FAULT;
        r->snapshot_length = 0;
        if (!debug(r, q->command, 0, b, &n))
            return r->fault ? TZ_FAULT : frame ? TZ_INVALID : TZ_UNSUPPORTED;
        if (n != 37) return TZ_INVALID;
        uint32_t size = tz_u16(b + 35);
        if (size < 4 || size > r->platform.ucode.state_bytes || size + TZ_UCODE_HEADER > TZ_SNAPSHOT_BYTES)
            return TZ_LIMIT;
        uint8_t di;
        tz_p64(r->snapshot, r->tick);
        tz_p64(r->snapshot + 8, r->logical_ms * 1000000);
        r->platform.read_io(r->platform.context, &di, r->snapshot + 16);
        memcpy(r->snapshot + 17, b, 35);
        if (!frame && !r->tick) r->snapshot[49] = di;
        for (unsigned off = 0; off < size; off += n) {
            n = 0;
            if (!debug(r, q->command, (uint16_t)(off + 1), b, &n))
                return r->fault ? TZ_FAULT : TZ_UNSUPPORTED;
            if (!n || n > TZ_PAYLOAD || n > size - off) return TZ_INVALID;
            memcpy(r->snapshot + TZ_UCODE_HEADER + off, b, n);
        }
        r->snapshot_length = size + TZ_UCODE_HEADER;
        tz_p32(b, r->snapshot_length);
        a->length = 4;
        return TZ_OK;
    }
    case TZ_SNAPSHOT: {
        r->snapshot_length = 0;
        if (!mode(r)) return TZ_NO_PROGRAM;
        if (len % 2 || len > TZ_PAYLOAD) return TZ_INVALID;
        uint32_t used = 2;
        tz_p16(r->snapshot, (uint16_t)(len / 2));
        for (unsigned j = 0; j < len; j += 2) {
            uint16_t index = tz_u16(p + j);
            n = 0;
            if (!debug(r, 0x21, index, b, &n)) return r->fault ? TZ_FAULT : TZ_INVALID;
            if (n > 264 || used + 4 + n > TZ_SNAPSHOT_BYTES) return TZ_LIMIT;
            tz_p16(r->snapshot + used, index);
            tz_p16(r->snapshot + used + 2, n);
            memcpy(r->snapshot + used + 4, b, n);
            used += 4 + n;
        }
        r->snapshot_length = used;
        tz_p32(b, used);
        tz_p64(b + 4, r->tick);
        tz_p64(b + 12, r->logical_ms * 1000000);
        a->length = 20;
        return TZ_OK;
    }
    case TZ_SNAPSHOT_READ: {
        if (len != 4) return TZ_INVALID;
        uint32_t off = tz_u32(p);
        if (!r->snapshot_length || off >= r->snapshot_length) return TZ_INVALID;
        uint32_t size = r->snapshot_length - off;
        if (size > TZ_PAYLOAD) size = TZ_PAYLOAD;
        memcpy(b, r->snapshot + off, size);
        a->length = (uint16_t)size;
        return TZ_OK;
    }
#ifdef TIZI_WITH_UCODE
    case TZ_DEPLOY_INFO: case TZ_DEPLOY_READ: case TZ_DEPLOY_BEGIN: case TZ_DEPLOY_WRITE:
    case TZ_DEPLOY_COMMIT: case TZ_DEPLOY_ROLLBACK: case TZ_DEPLOY_HISTORY: {
        if (!r->platform.ucode.service) return TZ_UNSUPPORTED;
        bool commit = q->command == TZ_DEPLOY_COMMIT;
        bool online = commit && len && p[0] == 1;
        if (online && (r->fault || r->pending_ms || mode(r) != TZ_MODE_UCODE)) return TZ_BUSY;
        if (q->command == TZ_DEPLOY_ROLLBACK && (r->state == TZ_RUNNING || r->pending_ms)) return TZ_BUSY;
        uint8_t status = r->platform.ucode.service(r->platform.context, q, a);
        if (status != TZ_OK) {
            if (r->engine.healthy && !r->engine.healthy(r->engine.context)) {
                r->fault = TZ_FAULT;
                stop(r, TZ_ERROR);
            }
            return status;
        }
        if (commit || q->command == TZ_DEPLOY_ROLLBACK) {
            r->period_ms = r->engine.period_ms(r->engine.context);
            r->pending_ms = r->snapshot_length = 0;
            if (!online) {
                r->tick = r->logical_ms = r->overruns = r->scan_us = r->fault = 0;
                stop(r, TZ_STOPPED);
            } else if (r->state == TZ_RUNNING) {
                r->next_us = now(r);
            }
        }
        if (q->command == TZ_DEPLOY_INFO) {
            b += a->length;
            b[0] = r->state;
            tz_p32(b+1, r->period_ms);
            tz_p32(b+5, r->scan_us);
            tz_p32(b+9, r->overruns);
            tz_p64(b+13, r->tick);
            tz_p32(b+21, r->platform.ucode.image_bytes);
            tz_p32(b+25, r->platform.ucode.state_bytes);
            a->length += 29;
        }
        return TZ_OK;
    }
#endif
    case TZ_DOWNLOAD_BEGIN:
        if (len != 9 || !(p[0] & r->platform.modes) ||
            (p[0] != 1 && p[0] != 2 && p[0] != TZ_MODE_UCODE)) return TZ_UNSUPPORTED;
        if (!tz_u32(p + 1) || tz_u32(p + 1) > r->platform.image_limit) return TZ_LIMIT;
        if (p[0] == TZ_MODE_UCODE && tz_u32(p + 1) > r->platform.ucode.image_bytes) return TZ_LIMIT;
        release(r);
        stop(r, TZ_DOWNLOADING);
        r->image_size = tz_u32(p + 1);
        r->image_expected_crc = tz_u32(p + 5);
        r->image_offset = 0;
        r->image_crc = ~0u;
        if (!r->platform.download_begin(r->platform.context, p[0], r->image_size)) {
            stop(r, r->fault ? TZ_ERROR : mode(r) ? TZ_STOPPED : TZ_EMPTY);
            return TZ_IO;
        }
        return TZ_OK;
    case TZ_DOWNLOAD_WRITE:
        if (r->state != TZ_DOWNLOADING) return TZ_BUSY;
        if (len < 5 || len > 260 || tz_u32(p) != r->image_offset ||
            len - 4 > r->image_size - r->image_offset) return TZ_INVALID;
        if (!r->platform.download_write(r->platform.context, r->image_offset, p + 4, (uint16_t)(len - 4))) return TZ_IO;
        r->image_crc = tz_crc_update(r->image_crc, p + 4, len - 4);
        r->image_offset += len - 4;
        return TZ_OK;
    case TZ_DOWNLOAD_COMMIT:
        if (len || r->state != TZ_DOWNLOADING) return TZ_INVALID;
        if (r->image_offset != r->image_size || ~r->image_crc != r->image_expected_crc) return TZ_IMAGE;
        if (!r->platform.download_commit(r->platform.context, r->image_expected_crc)) {
            r->platform.download_abort(r->platform.context);
            stop(r, r->fault ? TZ_ERROR : mode(r) ? TZ_STOPPED : TZ_EMPTY);
            return TZ_IMAGE;
        }
        r->tick = r->logical_ms = 0;
        r->overruns = r->scan_us = r->fault = 0;
        r->period_ms = r->engine.period_ms(r->engine.context);
        if (!r->period_ms) r->period_ms = 10;
        r->snapshot_length = 0;
        stop(r, r->fault ? TZ_ERROR : mode(r) ? TZ_STOPPED : TZ_EMPTY);
        return mode(r) ? TZ_OK : TZ_IMAGE;
    case TZ_DOWNLOAD_ABORT: if (len) return TZ_INVALID;
    r->platform.download_abort(r->platform.context);
        stop(r, r->fault ? TZ_ERROR : mode(r) ? TZ_STOPPED : TZ_EMPTY);
        return TZ_OK;
    default: return TZ_UNSUPPORTED;
    }
}
void tz_runtime_request(TzRuntime*r, uint32_t channel, const TzMessage*q, TzMessage*a)
{
    memset(a, 0, sizeof *a);
    a->flags = TZ_REPLY;
    a->command = q->command;
    a->sequence = q->sequence;
    a->session = q->session;
    if (q->flags || q->status || !q->sequence || q->length > TZ_PAYLOAD) {
        a->status = TZ_INVALID;
        return;
    }
    tz_runtime_poll(r);
    if (q->command == TZ_HELLO) {
        size_t token = r->platform.access_token ? strlen(r->platform.access_token) : 0;
        if (q->session || q->length != token || (token && memcmp(q->data, r->platform.access_token, token))) {
            a->status = TZ_DENIED;
            return;
        }
        if (r->session) {
            if (r->owner == channel && q->sequence == r->last_sequence && r->cached.command == TZ_HELLO) {
                *a = r->cached;
                return;
            }
            a->status = TZ_BUSY;
            return;
        }
        if (!++r->session_counter) ++r->session_counter;
        r->session = r->session_counter;
        r->owner = channel;
        a->session = r->session;
        a->data[0] = r->platform.modes;
        tz_p16(a->data + 1, TZ_PAYLOAD);
        tz_p32(a->data + 3, r->platform.image_limit);
        tz_p32(a->data + 7, TZ_SNAPSHOT_BYTES);
        a->data[11] = r->platform.di_count;
        a->data[12] = r->platform.do_count;
        tz_p16(a->data + 13, TZ_LEASE_MS);
        a->data[15]=r->platform.native_format;
        a->length = 16;
        r->last_sequence = q->sequence;
        r->last_request_crc = 0;
        r->last_seen_ms = (uint32_t)(now(r) / 1000);
        r->cached = *a;
        return;
    }
    if (!r->session || q->session != r->session || channel != r->owner) {
        a->status = TZ_SESSION;
        return;
    }
    uint32_t hash = tz_crc_update(tz_crc(q->data, q->length), &q->command, 1);
    if (q->sequence == r->last_sequence) {
        if (hash == r->last_request_crc) {
            *a = r->cached;
            r->last_seen_ms = (uint32_t)(now(r) / 1000);
        }
        else a->status = TZ_SEQUENCE;
        return;
    }
    if (q->sequence != r->last_sequence + 1) {
        a->status = TZ_SEQUENCE;
        return;
    }
    r->last_seen_ms = (uint32_t)(now(r) / 1000);
    a->status = execute(r, q, a);
    r->last_sequence = q->sequence;
    r->last_request_crc = hash;
    r->cached = *a;
}
