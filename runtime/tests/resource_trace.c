/* Drive the production VM with deterministic time and input samples. */
#include "tizi_resource.h"
#include "tizi_wire.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static uint64_t nanos(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

int main(int argc, char **argv)
{
    uint8_t image[TZ_RESOURCE_MAX_IMAGE + 1], state[TZ_RESOURCE_MAX_STATE], out = 0;
    TzResource vm;
    if (argc < 2) return 1;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 1;
    size_t size = fread(image, 1, sizeof image, f);
    bool failed = ferror(f);
    if (fclose(f) || failed) return 1;
    if (tz_resource_load(&vm, image, size, 8, 8, state, sizeof state) != TZ_RES_OK) return 2;
    if (argc == 3 && !strcmp(argv[2], "--bench")) {
        uint64_t sum = 0, max = 0;
        for (unsigned i = 0; i < 100000; ++i) {
            uint64_t start = nanos();
            if (!tz_resource_scan(&vm, i * vm.period_ms, i & 3, &out)) return 3;
            uint64_t elapsed = nanos() - start;
            sum += elapsed;
            if (elapsed > max) max = elapsed;
        }
        printf("%s image=%zu state=%u descriptor=%zu mean=%.2f ns max=%" PRIu64 " ns\n",
               argv[1], size, vm.state_size, sizeof vm, sum / 100000.0, max);
        return 0;
    }
    bool warm = argc == 3 && !strcmp(argv[2], "--warm-trace");
    unsigned scans = 0;
    uint32_t ms;
    unsigned di;
    while (scanf("%" SCNu32 " %u", &ms, &di) == 2) {
        if (di > 255) return 1;
        if (warm && scans++ == 64) {
            uint8_t record[TZ_RETAIN_MAX];
            size_t n = tz_resource_checkpoint(&vm, record, sizeof record);
            if (!tz_resource_warm_start(&vm, record, n)) return 5;
        }
        uint8_t previous = out;
        if (!tz_resource_scan(&vm, ms, (uint8_t)di, &out)) return previous == out ? 3 : 4;
        if (warm || (argc == 3 && !strcmp(argv[2], "--state-crc")))
            printf("%u %" PRIu32 "\n", out, tz_crc(state, vm.state_size));
        else printf("%u\n", out);
    }
    return 0;
}
