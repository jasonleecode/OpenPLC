/* Standalone Cortex-M0 trace checker. Only for the QEMU micro:bit machine. */
#include "tizi_resource.h"
#include "tizi_wire.h"
#define FIXTURE __attribute__((section(".fixtures")))
#include "cases.h"

extern const uint8_t code_end[];
#ifndef TZ_RESOURCE_NO_MATH
/* Freestanding single-threaded test image. Newlib libm expects errno storage. */
int *__errno(void)
{
    static int error;
    return &error;
}
#endif

extern volatile uint32_t stack_low[], stack_high[];
static TzResource vm;
static uint8_t state[TZ_RESOURCE_MAX_STATE];

static void host(unsigned op, const void *data)
{
    register unsigned r0 __asm__("r0") = op;
    register const void *r1 __asm__("r1") = data;
    __asm__ volatile("bkpt 0xab" : "+r"(r0) : "r"(r1) : "memory");
}

static void finish(unsigned code)
{
    unsigned data[] = {0x20026, code}; /* SYS_EXIT_EXTENDED */
    host(0x20, data);
    for (;;) {}
}

static void report(unsigned value)
{
    char digits[12];
    char *p = digits + sizeof digits;
    *--p = 0;
    *--p = '\n';
    do {
        *--p = '0' + value % 10;
        value /= 10;
    } while (value);
    host(4, p);
}

static unsigned high_water(void)
{
    volatile uint32_t *p = stack_low;
    while (p != stack_high && *p == 0xa5a5a5a5u) p++;
    if (p == stack_low) finish(3);
    return (uintptr_t)stack_high - (uintptr_t)p;
}

void run_cases(void)
{
    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; ++k) {
        TzResourceResult result = tz_resource_load(&vm, cases[k].image, cases[k].size, 8, 8, state, sizeof state);
#ifdef TZ_RESOURCE_NO_MATH
        if (cases[k].image[5] >= 7) {
            if (result != TZ_RES_VERSION) finish(4);
            continue;
        }
#endif
        if (result != TZ_RES_OK) finish(1);
        for (unsigned i = 0; i < sizeof inputs; ++i) {
#ifndef TZ_RESOURCE_NO_MATH
            if (vm.retain && i == 64) {
                static uint8_t checkpoint[TZ_RETAIN_MAX];
                size_t n = tz_resource_checkpoint(&vm, checkpoint, sizeof checkpoint);
                if (!tz_resource_warm_start(&vm, checkpoint, n)) finish(5);
            }
#endif
            uint8_t out;
            if (!tz_resource_scan(&vm, first_ms + i * 10u, inputs[i], &out) || out != cases[k].expected[i] ||
                tz_crc(state, vm.state_size) != cases[k].state_crc[i])
                finish(2);
        }
    }
    unsigned peak = high_water();
    host(4, "Cortex-M0: verified all outputs and state CRCs, stack watermark (B) = ");
    report(peak);
    host(4, "VM descriptor (B) = ");
    report(sizeof vm);
    host(4, "Flash including harness, excluding fixtures (B) = ");
    report((uintptr_t)code_end);
    finish(0);
}

/* Paint the stack before entering C so the measurement includes the harness. */
__attribute__((naked)) void reset(void)
{
    __asm__ volatile(
        "ldr r0, =stack_low\n"
        "ldr r1, =stack_high\n"
        "ldr r2, =0xa5a5a5a5\n"
        "1: stmia r0!, {r2}\n"
        "cmp r0, r1\n"
        "blo 1b\n"
        "bl run_cases\n"
        "b .\n");
}

__attribute__((section(".vectors")))
const uintptr_t vectors[] = {(uintptr_t)stack_high, (uintptr_t)reset};
