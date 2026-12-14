#include "retain.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The supervisor holds runtime.lock for this store. A candidate worker can
 * read a checkpoint but must never mutate it before the image is published. */
bool tz_retain_restore(TzRetainFile *file, TzResource *vm)
{
    if (!vm->retain) return false;
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/retain.bin", file->store);
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        if (errno != ENOENT) perror("UCODE RETAIN read");
        return false;
    }
    uint8_t record[TZ_RETAIN_MAX + 1];
    ssize_t n = read(fd, record, sizeof record);
    close(fd);
    if (n <= 0 || n > TZ_RETAIN_MAX || !tz_resource_warm_start(vm, record, (size_t)n)) {
        fprintf(stderr, "UCODE RETAIN record invalid or incompatible, using initial values\n");
        return false;
    }
    file->size = (size_t)n;
    memcpy(file->saved, record, file->size);
    return true;
}

static bool sync_store(const char *store)
{
    int dir = open(store, O_RDONLY | O_DIRECTORY);
    if (dir < 0) return false;
    bool ok = fsync(dir) == 0;
    close(dir);
    return ok;
}

bool tz_retain_save(TzRetainFile *file, const TzResource *vm)
{
    uint8_t record[TZ_RETAIN_MAX];
    size_t n = tz_resource_checkpoint(vm, record, sizeof record);
    if (!n || (n == file->size && !memcmp(record, file->saved, n))) return true;
    char temp[PATH_MAX], path[PATH_MAX];
    snprintf(temp, sizeof temp, "%s/retain-XXXXXX", file->store);
    snprintf(path, sizeof path, "%s/retain.bin", file->store);
    int fd = mkstemp(temp);
    if (fd < 0) return false;
    bool ok = write(fd, record, n) == (ssize_t)n && !fsync(fd);
    if (close(fd) || !ok || rename(temp, path)) {
        unlink(temp);
        return false;
    }
    if (!sync_store(file->store)) return false;
    file->size = n;
    memcpy(file->saved, record, n);
    return true;
}

bool tz_retain_clear(const char *store)
{
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/retain.bin", store);
    if (unlink(path)) return errno == ENOENT;
    return sync_store(store);
}
