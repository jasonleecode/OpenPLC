/* LPC824 NCC adapter. Core scheduling, session handling and wire protocol are shared with Linux. */
#include "bsp/lpc_chip/board.h"
#include "bsp/lpc_chip/iocon_8xx.h"
#include "bsp/lpc_chip/iap.h"
#include "shared_interface.h"
#include "tizi_runtime.h"
#define IMAGE_LIMIT (USER_FLASH_SIZE - 256u)
#define MANIFEST (USER_FLASH_BASE + IMAGE_LIMIT)
static volatile uint32_t ticks;
static uint32_t logic_ms;
static uint8_t outputs;
static bool loaded, needs_setup;
static TzRuntime runtime;
static TzParser parser;
static TzMessage request, reply;
static uint8_t encoded[TZ_ENCODED_MAX];
static union {
    uint32_t align;
    uint8_t bytes[256];
}
first, page;
static uint32_t upload_size, upload_offset;
static uint16_t page_used;
void SysTick_Handler(void)
{
    ticks++;
}
static uint64_t now_us(void*unused)
{
    (void)unused;
    static uint32_t previous;
    static uint64_t high;
    uint32_t current = ticks;
    if (current < previous) high += 0x100000000ULL;
    previous = current;
    return (high + current) * 1000;
}
static uint32_t get_tick(void)
{
    return logic_ms;
}
static void log_drop(const char*s)
{
    (void)s;
}
static bool get_di(uint8_t i)
{
    return i < PLC_DI_COUNT && Chip_GPIO_GetPinState(LPC_GPIO_PORT, 0, PLC_DI_BASE_PIN + i);
}
static void set_do(uint8_t i, bool v)
{
    if (i >= PLC_DO_COUNT) return;
    Chip_GPIO_SetPinState(LPC_GPIO_PORT, 0, PLC_DO_BASE_PIN + i, v);
    if (v) outputs |= 1u << i;
    else outputs &= ~(1u << i);
}
static const SystemAPI_t api = {
    get_tick, log_drop, set_do, get_di
};
static const UserLogic_t *const user = (const UserLogic_t*)USER_FLASH_BASE;
static bool code_pointer(const void*p)
{
    uintptr_t a = (uintptr_t)p;
    return (a & 1u) && a >= USER_FLASH_BASE + sizeof(UserLogic_t) && a < USER_FLASH_BASE + IMAGE_LIMIT;
}
static bool header_valid(const UserLogic_t*u)
{
    return u->magic == USER_LOGIC_MAGIC && u->version == USER_LOGIC_VERSION && u->di_count <= PLC_DI_COUNT &&
           u->do_count <= PLC_DO_COUNT && code_pointer(u->setup) && code_pointer(u->loop) && code_pointer(u->debug);
}
static bool image_valid(void)
{
    const uint8_t*m = (const uint8_t*)MANIFEST;
    uint32_t size = tz_u32(m + 4);
    return tz_u32(m) == 0x32505a54 && size >= sizeof(UserLogic_t) && size <= IMAGE_LIMIT && tz_u32(m + 12) == ~tz_u32(
        m + 8) && header_valid(user) && tz_crc((const uint8_t*)USER_FLASH_BASE, size) == tz_u32(m + 8);
}
static uint8_t mode(void*c)
{
    (void)c;
    return loaded ? 1 : 0;
}
static uint32_t period(void*c)
{
    (void)c;
    return loaded && user->scan_ms ? user->scan_ms : 10;
}
static bool reset(void*c)
{
    (void)c;
    if (!loaded) return false;
    logic_ms = 0;
    user->setup(&api);
    needs_setup = false;
    return true;
}
static bool scan(void*c, uint64_t ms)
{
    (void)c;
    if (!loaded) return false;
    logic_ms = (uint32_t)ms;
    user->loop();
    return true;
}
static bool debug(void*c, uint8_t op, uint16_t i, uint8_t*b, uint16_t*n)
{
    (void)c;
    return loaded && !needs_setup && user->debug(op, i, b, n);
}
static void off(void*c)
{
    (void)c;
    for (uint8_t i = 0; i < PLC_DO_COUNT; i++) set_do(i, false);
}
static void io(void*c, uint8_t*in, uint8_t*out)
{
    (void)c;
    *in = 0;
    for (uint8_t i = 0; i < PLC_DI_COUNT; i++) if (get_di(i)) *in |= 1u << i;
    *out = outputs;
}
static bool flash_page(uint32_t address, const uint8_t*b)
{
    if (address < USER_FLASH_BASE || address > USER_FLASH_BASE + USER_FLASH_SIZE - 256 || (address & 255)) return false;
    __disable_irq();
    uint8_t result = Chip_IAP_PreSectorForReadWrite(address / 1024, address / 1024);
    if (result == IAP_CMD_SUCCESS) result = Chip_IAP_CopyRamToFlash(address, (uint32_t*)b, 256);
    __enable_irq();
    return result == IAP_CMD_SUCCESS && !memcmp((const void*)address, b, 256);
}
static void abort_upload(void*c)
{
    (void)c;
    upload_size = upload_offset = page_used = 0;                               /* Boot validation rejects an incomplete image. */
}
static bool begin(void*c, uint8_t m, uint32_t size)
{
    (void)c;
    if (m != 1 || size < sizeof(UserLogic_t) || size > IMAGE_LIMIT) return false;
    loaded = false;
    upload_size = size;
    upload_offset = 0;
    page_used = 0;
    memset(first.bytes, 255, 256);
    memset(page.bytes, 255, 256);
    __disable_irq();
    uint8_t r = Chip_IAP_PreSectorForReadWrite(USER_FLASH_SECTOR_START, USER_FLASH_SECTOR_END);
    if (r == IAP_CMD_SUCCESS) r = Chip_IAP_EraseSector(USER_FLASH_SECTOR_START, USER_FLASH_SECTOR_END);
    __enable_irq();
    return r == IAP_CMD_SUCCESS;
}
static bool write_image(void*c, uint32_t offset, const uint8_t*b, uint16_t n)
{
    (void)c;
    if (offset != upload_offset || offset + n > upload_size) return false;
    while (n--) {
        if (upload_offset < 256) first.bytes[upload_offset] = *b++;
        else page.bytes[page_used++] = *b++;
        upload_offset++;
        if (page_used == 256) {
            if (!flash_page(USER_FLASH_BASE + upload_offset - 256, page.bytes)) return false;
            page_used = 0;
            memset(page.bytes, 255, 256);
        }
    }
    return true;
}
static bool commit(void*c, uint32_t expected)
{
    (void)c;
    if (upload_offset != upload_size || !header_valid((const UserLogic_t*)first.bytes)) return false;
    if (page_used && !flash_page(USER_FLASH_BASE + (upload_offset & ~255u), page.bytes)) return false;
    uint32_t head = upload_size < 256 ? upload_size : 256, crc = tz_crc_update(~0u, first.bytes, head);
    if (upload_size > 256) crc = tz_crc_update(crc, (const uint8_t*)(USER_FLASH_BASE + 256), upload_size - 256);
    if (~crc != expected || !flash_page(USER_FLASH_BASE, first.bytes)) return false;
    memset(page.bytes, 255, 256);
    tz_p32(page.bytes, 0x32505a54);
    tz_p32(page.bytes + 4, upload_size);
    tz_p32(page.bytes + 8, expected);
    tz_p32(page.bytes + 12, ~expected);
    if (!flash_page(MANIFEST, page.bytes)) return false;
    loaded = image_valid();
    return reset(NULL);
}
static __attribute__((noinline)) void respond(void)
{
    tz_runtime_request(&runtime, 1, &request, &reply);
    size_t n = tz_encode(&reply, encoded);
    for (size_t i = 0; i < n; i++) Board_UARTPutChar(encoded[i]);
}
int main(void)
{
    SystemCoreClockUpdate();
    Board_Init();
    for (uint8_t i = 0; i < PLC_DI_COUNT; i++) {
        Chip_GPIO_SetPinDIRInput(LPC_GPIO_PORT, 0, PLC_DI_BASE_PIN + i);
        Chip_IOCON_PinSetMode(LPC_IOCON, (CHIP_PINx_T)(IOCON_PIO16 + i), PIN_MODE_PULLDN);
    }
    for (uint8_t i = 0; i < PLC_DO_COUNT; i++) {
        set_do(i, false);
        Chip_GPIO_SetPinDIROutput(LPC_GPIO_PORT, 0, PLC_DO_BASE_PIN + i);
    }
    /* Nominal 1 s independent watchdog; only the main loop feeds it, never SysTick.
       NXP UM10800 / LPC824 WWDT: watchdog oscillator divided by four. */
    const uint32_t reset_reason = LPC_SYSCTL->SYSRSTSTAT;
    LPC_SYSCTL->SYSRSTSTAT = reset_reason;
    Chip_Clock_SetWDTOSC(WDTLFO_OSC_0_60, 64);
    LPC_SYSCTL->PDRUNCFG &= ~(1u << 6);
    Chip_WWDT_Init(LPC_WWDT);
    Chip_WWDT_SetTimeOut(LPC_WWDT, Chip_Clock_GetWDTOSCRate() / 4);
    Chip_WWDT_SetOption(LPC_WWDT, WWDT_WDMOD_WDRESET);
    Chip_WWDT_Start(LPC_WWDT);
    SysTick_Config(SystemCoreClock / 1000);
    loaded = image_valid();
    needs_setup = true;
    /* After a watchdog reset, do not re-enter possibly broken setup until an explicit reset command. */
    if (loaded && !(reset_reason & (1u << 2))) reset(NULL);
    TzEngine e = {
        NULL, mode, period, reset, scan, debug, NULL
    };
    TzPlatform p = {
        0
    };
    p.now_us = now_us;
    p.outputs_off = off;
    p.read_io = io;
    p.download_begin = begin;
    p.download_write = write_image;
    p.download_commit = commit;
    p.download_abort = abort_upload;
    p.modes = 1;
    p.native_format=2;
    p.di_count = PLC_DI_COUNT;
    p.do_count = PLC_DO_COUNT;
    p.image_limit = IMAGE_LIMIT;
    p.stop_on_disconnect = true;
    tz_runtime_init(&runtime, e, p, 1);
    if (reset_reason & (1u << 2)) {
        runtime.state = TZ_ERROR;
        runtime.fault = TZ_FAULT;
    }
    for (;;) {
        int ch = Board_UARTGetChar();
        if (ch >= 0 && tz_feed(&parser, (uint8_t)ch, ticks, &request) == 1) {
            respond();
        }
        tz_runtime_poll(&runtime);
        __disable_irq();
        Chip_WWDT_Feed(LPC_WWDT);
        __enable_irq();
    }
}
