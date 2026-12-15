#include "tizi_resource.h"
#include "tizi_wire.h"
#include <assert.h>
#include <stdio.h>

/* Independent fixture for the latch.tzil sample. */
static const uint8_t latch[] = {1,0, 5,16, 4,1, 8,16, 8,8, 10,0,20,0,0,0, 8,9, 255};
static TzResource vm;
static uint8_t state[TZ_RESOURCE_MAX_STATE], image[TZ_RESOURCE_MAX_IMAGE];

static void seal(uint8_t *bytes, size_t size)
{
    tz_p32(bytes + 8, (uint32_t)size);
    tz_p32(bytes + size - 4, tz_crc(bytes, size - 4));
}

static size_t make_image(const uint8_t *code, size_t len)
{
    const uint8_t header[] = {'T','Z','R','S',1,1,10,0,0,0,0,0,2,2,1,0,8,0,0,0};
    memcpy(image, header, sizeof header);
    memcpy(image + sizeof header, code, len);
    size_t size = sizeof header + len + 4;
    seal(image, size);
    return size;
}

static TzResourceResult load(size_t size)
{
    return tz_resource_load(&vm, image, size, 2, 2, state, sizeof state);
}

static void step(uint32_t now, uint8_t di, uint8_t expected)
{
    uint8_t dout = 0xff;
    assert(tz_resource_scan(&vm, now, di, &dout) && dout == expected);
}

static uint64_t test_now(void *context)
{
    uint64_t *ticks = context;
    return (*ticks)++;
}

static void test_limits(void)
{
    assert(load(make_image(latch, sizeof latch)) == TZ_RES_OK);
    uint8_t out = 42;
    TzScanLimits limits = {.instructions = 7};
    assert(!tz_resource_scan_limited(&vm, 0, 1, &out, &limits));
    assert(vm.fault == TZ_VM_BUDGET && vm.fault_pc == sizeof latch - 1 && out == 42);
    assert(!tz_resource_scan(&vm, 1, 0, &out) && out == 42);
    tz_resource_reset(&vm);
    limits.instructions = 8;
    assert(tz_resource_scan_limited(&vm, 0, 1, &out, &limits) && out == 1);
    uint64_t ticks = UINT64_MAX;
    limits.timeout_us = 1;
    limits.now_us = test_now;
    limits.context = &ticks;
    assert(!tz_resource_scan_limited(&vm, 10, 2, &out, &limits));
    assert(vm.fault == TZ_VM_TIMEOUT && vm.fault_pc == sizeof latch - 1 && out == 1);
    tz_resource_reset(&vm);
    limits.instructions = 34;
    assert(!tz_resource_scan_limited(&vm, 20, 2, &out, &limits));
    assert(vm.fault == TZ_VM_TIMEOUT && vm.fault_pc == 4 && out == 1);
    tz_resource_reset(&vm);
    step(30, 0, 0);
}

static bool test_filter(uint8_t *private_state, bool input, uint32_t pt, uint32_t now)
{
    assert(pt == 20 && now == 10 && *private_state == 0);
    ++*private_state;
    return input;
}

static void test_firmware(void)
{
    /* Independent v17 fixture, one filter, 20 ms debounce, Q0 via M0. */
    uint8_t blob[100] = {'T','Z','R','S',1,17,10,0,100,0,0,0,1,1,0,0,12,
        [63]=1, [72]=1, 1,128,1,1,2,1,6,0, 1,0,30,0,20,0,0,0,8,16,1,16,8,8,255};
    seal(blob, sizeof blob);
    const TzFirmwareRegistry *catalog = tz_firmware_default();
    assert(catalog->count && catalog->blocks[0].id == 0x8001);
    TzFirmwareError error;
    assert(tz_resource_load(&vm, blob, sizeof blob, 1, 1, state, sizeof state) == TZ_RES_OK);
    step(UINT32_MAX - 14, 1, 0);
    step(UINT32_MAX - 4, 1, 0);
    step(5, 1, 1);
    step(15, 0, 1);
    step(25, 1, 1);
    step(35, 0, 1);
    step(55, 0, 0);
    uint8_t backup[12];
    memcpy(backup, state, sizeof backup);
    TzFirmwareBlock blocks[] = {catalog->blocks[0], catalog->blocks[0]};
    TzFirmwareRegistry target = {blocks, 0};
    for (unsigned i = 0; i < 9; ++i) {
        blocks[0] = catalog->blocks[0];
        target.count = i == 0 ? 0 : i == 1 ? 2 : 1;
        switch (i) {
        case 2: ++blocks[0].version; break;
        case 3: ++blocks[0].state_bytes; break;
        case 4: ++blocks[0].input_type; break;
        case 5: ++blocks[0].preset_type; break;
        case 6: ++blocks[0].output_type; break;
        case 7: ++blocks[0].id; break;
        case 8: blocks[0].call = NULL; break;
        }
        assert(tz_resource_load_bound(&vm, blob, sizeof blob, 1, 1, state, sizeof state,
                                      &target, &error) == TZ_RES_FIRMWARE);
        assert(error.id == 0x8001 && error.version == 1 && !strcmp(error.name, "TZ_DI_FILTER"));
        assert(vm.registry == catalog && !memcmp(state, backup, sizeof backup));
    }
    blocks[0] = catalog->blocks[0];
    blocks[0].call = test_filter;
    assert(tz_resource_load_bound(&vm, blob, sizeof blob, 1, 1, state, sizeof state,
                                  &target, &error) == TZ_RES_OK);
    step(10, 1, 1);
    tz_resource_reset(&vm);
    step(10, 1, 1);
    const uint8_t mutations[][2] = {
        {5,16}, {72,0}, {72,33}, {73,2}, {74,0}, {75,0}, {76,2}, {77,1}, {78,2},
        {79,5}, {80,1}, {84,1}, {88,128}, {16,11}
    };
    for (size_t i = 0; i < sizeof mutations / sizeof mutations[0]; ++i) {
        memcpy(image, blob, sizeof blob);
        image[mutations[i][0]] = mutations[i][1];
        seal(image, sizeof blob);
        assert(load(sizeof blob) != TZ_RES_OK);
    }
    for (size_t size = 76; size < sizeof blob; ++size) {
        memcpy(image, blob, size);
        seal(image, size);
        assert(load(size) != TZ_RES_OK);
    }
    assert(load(make_image(latch, sizeof latch)) == TZ_RES_OK);
}

static void test_execution(void)
{
    TzExecution e = {0};
    assert(load(make_image(latch, sizeof latch)) == TZ_RES_OK);
    uint8_t out = 42;
    uint8_t points[] = {TZ_EXEC_POINTS, 0,0, 8,0};
    assert(tz_execution_configure(&vm, &e, points, sizeof points));
    for (unsigned pc = 0; pc < 3; ++pc) {
        points[3] = (uint8_t)pc;
        assert(tz_execution_configure(&vm, &e, points, sizeof points) == (pc == 2));
        if (pc < 2) assert(e.points[1] == 8);
    }
    points[3] = 8;
    assert(tz_execution_configure(&vm, &e, points, sizeof points));
    assert(tz_resource_execute(&vm, 10, 1, &out, NULL, &e));
    assert(e.reason == TZ_HALT_BREAK && e.pc == 0);
    e.single = true;
    assert(tz_resource_execute(&vm, 20, 2, &out, NULL, &e));
    assert(e.reason == TZ_HALT_STEP && e.pc == 2 && e.acc == 1 && e.logical_ms == 10);
    assert(tz_resource_execute(&vm, 30, 2, &out, NULL, &e));
    assert(e.reason == TZ_HALT_BREAK && e.pc == 8 && e.working[1] == 1);
    assert(out == 42 && !state[1]);
    uint8_t condition[] = {TZ_EXEC_CONDITION, 0, TZ_EDIT_I, 0, 1};
    assert(tz_execution_configure(&vm, &e, condition, sizeof condition));
    assert(tz_resource_execute(&vm, 40, 2, &out, NULL, &e));
    assert(e.reason == TZ_HALT_CONDITION && state[1] == 1 && out == 1);
    assert(tz_execution_configure(&vm, &e, condition, 1));
    assert(tz_execution_configure(&vm, &e, points, 1));

    // The same predicate is false before ST M0 and true at the next PC.
    // A malformed replacement must not clear it or the unrelated point.
    tz_resource_reset(&vm);
    uint8_t when[] = {TZ_EXEC_WHEN, 2, 6,0, 8,0, 0,TZ_EDIT_M,0,1};
    assert(tz_execution_configure(&vm, &e, points, sizeof points));
    assert(tz_execution_configure(&vm, &e, when, sizeof when));
    assert(e.count == 1 && e.points[0] == 0 && e.conditional_count == 2);
    for (size_t n = 2; n < sizeof when; ++n)
        assert(!tz_execution_configure(&vm, &e, when, n));
    assert(tz_resource_execute(&vm, 10, 1, &out, NULL, &e));
    assert(e.reason == TZ_HALT_BREAK && e.pc == 0);
    assert(tz_resource_execute(&vm, 10, 1, &out, NULL, &e));
    assert(e.reason == TZ_HALT_BREAK && e.pc == 8 && !state[1]);
    assert(tz_execution_configure(&vm, &e, points, 1));
    assert(tz_execution_configure(&vm, &e, when, 1));
    assert(tz_resource_execute(&vm, 10, 1, &out, NULL, &e));
    assert(!tz_execution_pending(&e) && state[1] && out == 1);

    tz_resource_reset(&vm);
    TzScanLimits limits = {.instructions = 2};
    e.single = true;
    assert(tz_resource_execute(&vm, 50, 1, &out, &limits, &e));
    e.single = true;
    assert(!tz_resource_execute(&vm, 60, 0, &out, &limits, &e));
    assert(vm.fault == TZ_VM_BUDGET && vm.fault_pc == 4 && !state[1]);
    tz_resource_reset(&vm);
    uint64_t ticks = 0;
    limits = (TzScanLimits){.instructions=9, .timeout_us=2, .now_us=test_now, .context=&ticks};
    e.single = true;
    assert(tz_resource_execute(&vm, 70, 1, &out, &limits, &e));
    ticks += 1000000; /* waiting at a breakpoint does not consume execution time */
    e.single = true;
    assert(!tz_resource_execute(&vm, 80, 0, &out, &limits, &e));
    assert(vm.fault == TZ_VM_TIMEOUT && vm.fault_pc == 4 && !state[1]);
}

static void test_edits(void)
{
    assert(load(make_image(latch, sizeof latch)) == TZ_RES_OK);
    TzForces forces = {0};
    vm.forces = &forces;
    uint8_t reply[2 * TZ_FORCE_MAX], snapshot[8];
    uint16_t n;
    uint8_t edit[] = {TZ_FORCE, TZ_EDIT_M, 0, 1};
    assert(tz_resource_edit(&vm, edit, sizeof edit, reply, &n) && n == 2);
    step(0, 2, 0); /* Stop resets the underlying latch, forced read stays on. */
    tz_resource_debug_state(&vm, 0, snapshot, sizeof snapshot);
    assert(!state[1] && snapshot[1] == 1);
    edit[0] = TZ_RELEASE;
    assert(tz_resource_edit(&vm, edit, 3, reply, &n) && n == 0);
    step(10, 0, 0);
    edit[0] = TZ_FORCE;
    edit[1] = TZ_EDIT_I;
    assert(tz_resource_edit(&vm, edit, 4, reply, &n));
    step(20, 0, 1);
    tz_resource_reset(&vm);
    assert(!forces.count);
    step(30, 0, 0);
    vm.forces = NULL;
}

static void test_scans(void)
{
    size_t n = make_image(latch, sizeof latch);
    assert(n == 43 && load(n) == TZ_RES_OK && vm.period_ms == 10 && vm.state_size == 8);
    step(0, 0, 0);
    step(10, 1, 1);
    step(29, 0, 1);
    step(30, 0, 3);
    step(31, 3, 0);
    step(32, 0, 0);
    step(UINT32_MAX - 9, 1, 1);
    step(9, 0, 1);
    step(10, 0, 3);
    step(UINT32_MAX - 8, 0, 3);
    tz_resource_reset(&vm);
    step(0, 0, 0);

    uint8_t alternate[43];
    memcpy(alternate, image, n);
    alternate[15] = 1;
    seal(alternate, n);
    assert(tz_resource_load(&vm, alternate, n, 2, 2, state, 8) == TZ_RES_OK);
    step(0, 0, 1);
    step(10, 2, 0);
    tz_resource_reset(&vm);
    step(20, 0, 1);
    assert(tz_resource_load(&vm, image, n, 1, 2, state, sizeof state) == TZ_RES_CAPACITY);
    assert(tz_resource_load(&vm, image, n, 2, 1, state, sizeof state) == TZ_RES_CAPACITY);
    assert(tz_resource_load(&vm, image, n, 2, 2, state, 7) == TZ_RES_CAPACITY);
    image[20] = 0;
    seal(image, n);
    assert(load(n) == TZ_RES_CODE);
    step(40, 0, 3); /* rejected replacements preserve code and timer */
}

static void test_validation(void)
{
    size_t n = make_image(latch, sizeof latch);
    for (size_t i = 0; i < n; i++) assert(load(i) != TZ_RES_OK);
    assert(load(TZ_RESOURCE_MAX_IMAGE + 1) == TZ_RES_FORMAT);
    image[15] ^= 1;
    assert(load(n) == TZ_RES_CRC);
    const uint8_t mutations[][2] = {
        {0,0}, {4,2}, {5,2}, {6,0}, {12,9}, {13,9}, {14,9}, {16,4}, {18,1},
        {20,5}, {21,2}, {23,24}, {26,88}, {27,0}, {29,10}, {31,1}, {35,128}, {38,9}
    };
    for (size_t i = 0; i < sizeof mutations / sizeof mutations[0]; i++) {
        make_image(latch, sizeof latch);
        image[mutations[i][0]] = mutations[i][1];
        seal(image, n);
        assert(load(n) != TZ_RES_OK);
    }
    for (size_t i = 0; i < sizeof latch; i++) {
        size_t truncated = make_image(latch, i);
        assert(load(truncated) == TZ_RES_CODE);
    }
    const uint8_t duplicate[] = {1,0, 10,0,0,0,0,0, 10,0,0,0,0,0, 255};
    assert(load(make_image(duplicate, sizeof duplicate)) == TZ_RES_CODE);
    const uint8_t trailing[] = {1,0,255,9};
    assert(load(make_image(trailing, sizeof trailing)) == TZ_RES_CODE);
}

static void test_boolean(void)
{
    for (uint8_t op = 1; op <= 7; op++) {
        const uint8_t code[] = {1,0, op,1, 8,8, 9, 8,9, 255};
        assert(load(make_image(code, sizeof code)) == TZ_RES_OK);
        for (uint8_t i = 0; i < 4; i++) {
            bool a = i & 1, b = i & 2;
            bool result[] = {false, b, !b, a && b, a && !b, a || b, a || !b, a != b};
            step(0, i, result[op] ? 1 : 2);
        }
    }
}

static uint64_t profile_clock(void *context)
{
    uint64_t *ticks = context;
    *ticks += 1200;
    return *ticks;
}

static void test_profiles_and_restart(void)
{
    size_t n = make_image(latch, sizeof latch);
    uint8_t container[256] = {0};
    memcpy(container, image, 20);
    container[4] = 2;
    tz_p16(container+20, 1);
    tz_p32(container+22, 32);
    tz_p16(container+58, 2);
    tz_p32(container+60, 12);
    tz_p16(container+66, sizeof latch - 1);
    tz_p32(container+68, 1);
    tz_p16(container+76, 3);
    tz_p32(container+78, (uint32_t)n);
    memcpy(container+82, image, n);
    n += 86;
    seal(container, n);
    assert(tz_resource_load(&vm, container, n, 2, 2, state, sizeof state) == TZ_RES_OK);
    uint64_t ticks = 0;
    TzProfile profile = {0};
    TzScanLimits limits = {.now_us=profile_clock, .context=&ticks, .timeout_us=10000};
    vm.profile = &profile;
    uint8_t out = 0;
    assert(tz_resource_scan_limited(&vm, 0, 1, &out, &limits));
    assert(profile.tasks[0].count == 1 && profile.tasks[0].last_us == 1200 && profile.tasks[0].overruns == 1);
    assert(profile.scan.count == 1 && profile.scan.max_us == profile.scan.min_us && state[1] == 1);
    TzExecution e = {0};
    assert(tz_resource_restart(&vm, &e, TZ_HOT_START, NULL, 0) && state[1] == 1 && !state[0]);
    assert(!tz_resource_restart(&vm, &e, TZ_WARM_START, NULL, 0) && state[1] == 1);
    assert(tz_resource_restart(&vm, &e, TZ_COLD_START, NULL, 0) && !state[1] && !profile.scan.count);
    tz_p32(container+72, 1);
    seal(container, n);
    assert(tz_resource_load(&vm, container, n, 2, 2, state, sizeof state) == TZ_RES_OK);
    vm.profile = &profile;
    out = 7;
    assert(!tz_resource_scan_limited(&vm, 10, 1, &out, &limits));
    assert(vm.fault == TZ_VM_WATCHDOG && out == 7 && !tz_resource_restart(&vm, &e, TZ_HOT_START, NULL, 0));
    assert(tz_resource_restart(&vm, &e, TZ_COLD_START, NULL, 0));
    assert(!tz_resource_scan(&vm, 10, 1, &out) && vm.fault == TZ_VM_CLOCK);
}

int main(void)
{
    test_profiles_and_restart();
    test_limits();
    test_firmware();
    test_execution();
    test_edits();
    test_scans();
    test_validation();
    test_boolean();
    puts("TZRS v1 validation, logic, latch and TON passed");
    return 0;
}
