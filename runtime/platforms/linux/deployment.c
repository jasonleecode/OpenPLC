#define _GNU_SOURCE
#include "deployment.h"
#include <fcntl.h>
#include <openssl/sha.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* TZDP contains the unmodified TZRS, a sorted relocation table and optional
 * opaque project bytes. The runtime never interprets project filenames. */
bool tz_package_open(TzPackage *p, const char *path)
{
    memset(p, 0, sizeof *p);
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 24 || st.st_size > TZ_DEPLOY_LIMIT) {
        close(fd);
        return false;
    }
    p->size = (uint32_t)st.st_size;
    uint8_t *data = malloc(p->size);
    bool ok = data && read(fd, data, p->size) == (ssize_t)p->size;
    close(fd);
    if (!ok) goto fail;
    p->length = p->size;
    p->image = data;
    if (!memcmp(data, "TZDP", 4)) {
        if (p->size < 36 || tz_crc(data, p->size-4) != tz_u32(data+p->size-4)) goto fail;
        p->length = tz_u32(data+4);
        p->count = tz_u32(data+8);
        p->source = tz_u32(data+12);
        if (p->count > 4096 || 36ull + p->length + 18ull*p->count + p->source != p->size) goto fail;
        p->image = data + 32;
        p->rows = p->image + p->length;
    }
    if (p->length < 24 || p->length > TZ_RESOURCE_MAX_IMAGE || memcmp(p->image, "TZRS", 4)) goto fail;
    p->data = data;
    return true;
fail:
    free(data);
    return false;
}

static void slot_path(const TzHost *h, unsigned slot, char path[PATH_MAX])
{
    if (!slot && h->mode == TZ_MODE_UCODE) snprintf(path, PATH_MAX, "%s", h->loaded);
    else snprintf(path, PATH_MAX, "%s/%s", h->store, slot ? "previous.bin" : "program.bin");
}

/* Each durable prefix belongs to exactly one digest. Reopening a transfer
 * checks both its identity and the on-disk length, including after restart. */
static uint8_t stage(TzHost *h, const TzMessage *q, TzMessage *a)
{
    char path[PATH_MAX], meta[PATH_MAX];
    snprintf(path, sizeof path, "%s/pending.bin", h->store);
    snprintf(meta, sizeof meta, "%s/pending.id", h->store);
    const uint8_t *p = q->data;
    uint8_t id[37];
    if (q->command == TZ_DEPLOY_BEGIN) {
        if (q->length != 36 || tz_u32(p) < 36 || tz_u32(p) > TZ_DEPLOY_LIMIT) return TZ_LIMIT;
        int fd = open(meta, O_RDWR|O_CREAT|O_NOFOLLOW, 0600);
        if (fd < 0) return TZ_IO;
        bool same = read(fd, id, sizeof id) == 36 && !memcmp(id, p, 36);
        int out = open(path, O_RDWR|O_CREAT|O_NOFOLLOW, 0600);
        off_t offset = out < 0 ? -1 : lseek(out, 0, SEEK_END);
        if (offset >= 0 && (!same || offset > tz_u32(p))) {
            offset = ftruncate(out, 0) || fsync(out) || ftruncate(fd, 0) ||
                     pwrite(fd, p, 36, 0) != 36 || fsync(fd) ? -1 : 0;
        }
        if (out >= 0) close(out);
        close(fd);
        if (offset < 0) return TZ_IO;
        tz_p32(a->data, (uint32_t)offset);
        a->length = 4;
        return TZ_OK;
    }
    int fd = open(meta, O_RDONLY|O_NOFOLLOW);
    if (fd < 0) return TZ_INVALID;
    bool valid = read(fd, id, sizeof id) == 36 && tz_u32(id) <= TZ_DEPLOY_LIMIT;
    close(fd);
    if (!valid) return TZ_INVALID;
    if (q->command == TZ_DEPLOY_WRITE) {
        if (q->length <= 4 || q->length > 260 || (uint64_t)tz_u32(p) + q->length-4 > tz_u32(id)) return TZ_INVALID;
        fd = open(path, O_WRONLY|O_NOFOLLOW);
        if (fd < 0) return TZ_IO;
        bool ok = lseek(fd, 0, SEEK_END) == tz_u32(p) && write(fd, p+4, q->length-4) == q->length-4;
        close(fd);
        return ok ? TZ_OK : TZ_INVALID;
    }
    if (q->length != 33 || p[0] > 1 || memcmp(p+1, id+4, 32)) return TZ_INVALID;
    fd = open(path, O_RDWR|O_NOFOLLOW);
    if (fd < 0) return TZ_IO;
    off_t size = lseek(fd, 0, SEEK_END);
    bool ready = size == tz_u32(id) && !fsync(fd);
    close(fd);
    if (!ready) return TZ_INVALID;
    TzPackage next, old = {0};
    uint8_t digest[32];
    bool valid_image = tz_package_open(&next, path) && next.rows &&
        SHA256(next.data, next.size, digest) && !memcmp(digest, id+4, 32);
    if (!valid_image) {
        free(next.data);
        unlink(meta);
        unlink(path);
        return TZ_IMAGE;
    }
    bool online = p[0] == 1;
    if (online && (!tz_package_open(&old, h->loaded) || !old.rows ||
                   memcmp(old.data+16, next.data+16, 16) || !tz_capture_state(h, &old))) {
        free(next.data);
        free(old.data);
        return TZ_IMAGE;
    }
    free(next.data);
    bool ok = tz_publish(h, path, TZ_MODE_UCODE, false, online ? &old : NULL);
    free(old.data);
    if (!ok) return TZ_IMAGE;
    unlink(meta);
    tz_p16(a->data, h->migrated);
    a->length = 2;
    return TZ_OK;
}

#define FAULT_BYTES 56
#define FAULT_COUNT 16
static unsigned history(TzHost *h, uint8_t *buffer)
{
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/faults.bin", h->store);
    int fd = open(path, O_RDONLY|O_NOFOLLOW);
    if (fd < 0) return 0;
    ssize_t n = read(fd, buffer, FAULT_COUNT*FAULT_BYTES);
    close(fd);
    return n < 0 || n%FAULT_BYTES ? 0 : (unsigned)n;
}

void tz_log_fault(void *context, uint64_t tick, uint64_t logical)
{
    TzHost *h = context;
    uint8_t data[(FAULT_COUNT+1)*FAULT_BYTES] = {0};
    unsigned size = history(h, data+FAULT_BYTES);
    tz_p64(data, time(NULL));
    tz_p64(data+8, tick);
    tz_p64(data+16, logical);
    uint16_t n = 0;
    uint8_t detail[264] = {0};
    if (tz_host_engine(h).debug(h, TZ_UCODE_FAULT, 0, detail, &n) && n >= 35) {
        memcpy(data+24, detail+32, n >= 39 ? 7 : 3);
        memcpy(data+32, detail, 24);
    }
    if (size < FAULT_COUNT*FAULT_BYTES) size += FAULT_BYTES;
    char path[PATH_MAX], temp[PATH_MAX];
    snprintf(path, sizeof path, "%s/faults.bin", h->store);
    snprintf(temp, sizeof temp, "%s/faults-XXXXXX", h->store);
    int fd = mkstemp(temp);
    if (fd < 0) return;
    bool ok = write(fd, data, size) == (ssize_t)size && !fsync(fd);
    if (close(fd) || !ok || rename(temp, path)) unlink(temp);
}

uint8_t tz_deployment(void *context, const TzMessage *q, TzMessage *a)
{
    TzHost *h = context;
    const uint8_t *p = q->data;
    if (q->command == TZ_DEPLOY_HISTORY) {
        uint8_t data[FAULT_BYTES*FAULT_COUNT];
        if (q->length != 1 || p[0] >= 4) return TZ_INVALID;
        unsigned size = history(h, data), offset = p[0]*4*FAULT_BYTES;
        if (offset < size) {
            a->length = size-offset > 4*FAULT_BYTES ? 4*FAULT_BYTES : size-offset;
            memcpy(a->data, data+offset, a->length);
        }
        return TZ_OK;
    }
    if (q->command >= TZ_DEPLOY_BEGIN && q->command <= TZ_DEPLOY_COMMIT)
        return stage(h, q, a);
    bool rollback = q->command == TZ_DEPLOY_ROLLBACK;
    if (q->length != (rollback ? 32 : q->command == TZ_DEPLOY_READ ? 5 : 1)) return TZ_INVALID;
    unsigned slot = rollback ? 1 : p[0];
    if (slot > 1) return TZ_INVALID;
    char path[PATH_MAX];
    slot_path(h, slot, path);
    if (q->command == TZ_DEPLOY_READ) {
        if (!h->read_size || h->read_slot != slot || tz_u32(p+1) >= h->read_size) return TZ_INVALID;
        int fd = open(path, O_RDONLY|O_NOFOLLOW);
        if (fd < 0) return TZ_IO;
        ssize_t n = pread(fd, a->data, TZ_PAYLOAD, tz_u32(p+1));
        close(fd);
        if (n <= 0) return TZ_IO;
        a->length = n;
        return TZ_OK;
    }
    TzPackage item;
    uint8_t digest[32];
    if (!tz_package_open(&item, path)) {
        if (rollback) return TZ_NO_PROGRAM;
        memset(a->data, 0, 48);
        a->length = 48;
        h->read_size = 0;
        return TZ_OK;
    }
    bool valid = SHA256(item.data, item.size, digest) &&
        tz_resource_load(&item.vm, item.image, item.length, 4, 4, item.state, sizeof item.state) == TZ_RES_OK;
    if (valid && !rollback) {
        tz_p32(a->data, item.size);
        tz_p32(a->data+4, item.length);
        tz_p32(a->data+8, item.source);
        tz_p32(a->data+12, item.vm.state_size);
        memcpy(a->data+16, digest, 32);
        a->length = 48;
        h->read_size = item.size;
        h->read_slot = slot;
    }
    free(item.data);
    if (!valid) return TZ_IMAGE;
    if (!rollback) return TZ_OK;
    if ((h->mode && h->mode != TZ_MODE_UCODE) || memcmp(p, digest, 32)) return TZ_INVALID;
    return tz_publish(h, path, TZ_MODE_UCODE, true, NULL) ? TZ_OK : TZ_IMAGE;
}
