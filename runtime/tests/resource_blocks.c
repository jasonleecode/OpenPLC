/* Compare both the public pins and the individual instance states. */
#include "tizi_resource.h"
#include "tizi_wire.h"
#include "accessor.h"
#include "iec_std_lib.h"
#include <assert.h>

TIME __CURRENT_TIME;
BOOL __DEBUG;

static TIME time_ms(unsigned ms)
{
    return (TIME){ms / 1000, (ms % 1000) * 1000000};
}

static unsigned millis(TIME value)
{
    return value.tv_sec * 1000 + value.tv_nsec / 1000000;
}

static void compare_bistable(TzResource *vm)
{
    SR sr = {0};
    RS rs = {0};
    R_TRIG rise = {0};
    F_TRIG fall = {0};
    uint32_t seed = 7;
    for (unsigned i = 0; i < 1024; ++i) {
        if (i % 256 == 0) {
            tz_resource_reset(vm);
            SR_init__(&sr, 0);
            RS_init__(&rs, 0);
            R_TRIG_init__(&rise, 0);
            F_TRIG_init__(&fall, 0);
        }
        seed = seed * 1664525u + 1013904223u;
        uint8_t in = (i % 256 < 16) ? i % 16 : seed >> 28;
        bool start = in & 1, stop = in & 2;
        uint8_t expected = 0;
        for (unsigned call = 0; call < 2; ++call) {
            if (in & (4u << call)) {
                sr.S1.value = call ? stop && !sr.Q1.value : start;
                sr.R.value = call ? start : stop;
                rs.S.value = call ? stop : start;
                rs.R1.value = call ? start && rs.Q1.value : stop;
                rise.CLK.value = fall.CLK.value = call ? stop : start;
                SR_body__(&sr);
                RS_body__(&rs);
                R_TRIG_body__(&rise);
                F_TRIG_body__(&fall);
            }
            expected |= (sr.Q1.value | rs.Q1.value << 1 | rise.Q.value << 2 |
                         fall.Q.value << 3) << (4 * call);
        }
        uint8_t out;
        assert(tz_resource_scan(vm, i * vm->period_ms, in, &out));
        assert(out == expected);
    }
}

static uint32_t real_bits(REAL value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}

static void compare_bits(TzResource *vm)
{
    BYTE mask = 0;
    WORD word = 0;
    DWORD flags = 0;
    for (unsigned i = 0; i < 1024; ++i) {
        if (i % 256 == 0) {
            tz_resource_reset(vm);
            mask = 0xa5;
            word = 0xface;
            flags = 0x80000000u;
            assert(tz_u32(vm->state + vm->offsets[3]) == 0x3fa00000u);
            assert(tz_u32(vm->state + vm->offsets[6]) == flags);
        }
        uint8_t in = (i ^ (i >> 2)) & 3;
        if (in & 1) {
            mask = (BYTE)~mask;
            word ^= 0x8000;
        }
        flags |= 0xff;
        if (in & 2) flags ^= 0x80000000u;
        uint8_t out;
        assert(tz_resource_scan(vm, i * vm->period_ms, in, &out));
        assert(out == ((flags >> 31) | ((word > 32767 && mask == 0xa5) << 1)));
        assert(vm->state[vm->offsets[4]] == mask);
        assert(tz_u16(vm->state + vm->offsets[5]) == word);
        assert(tz_u32(vm->state + vm->offsets[6]) == flags);
    }
}

static void compare_math(TzResource *vm)
{
    REAL phase = -1.0f;
    uint32_t seed = 37;
    const uint8_t *values = vm->state + vm->offsets[3];
    for (unsigned i = 0; i < 1024; ++i) {
        seed = seed * 1664525u + 1013904223u;
        uint8_t in = i < 16 ? 0 : seed >> 30;
        phase += (in & 1) ? -0.375f : 0.125f;
        REAL angle = (in & 2) ? phase * 1.0e30f : phase;
        REAL root = SQRT_REAL(1, NULL, ABS_REAL(1, NULL, angle));
        REAL sine = SIN_REAL(1, NULL, angle);
        REAL cosine = COS_REAL(1, NULL, angle);
        REAL growth = EXP_REAL(1, NULL, LIMIT_REAL(1, NULL, -104.0f, phase, 88.0f));
        uint8_t out;
        assert(tz_resource_scan(vm, i * vm->period_ms, in, &out));
        assert(out == ((sine > 0.0f) | ((growth > 1.0f) << 1)));
        assert(tz_u32(values + 8) == real_bits(root));
        assert(tz_u32(values + 12) == real_bits(sine));
        assert(tz_u32(values + 16) == real_bits(cosine));
        assert(tz_u32(values + 20) == real_bits(growth));
    }
}

static void compare_real(TzResource *vm)
{
    REAL level = -2.5f, filtered = 0.1f;
    uint32_t seed = 13;
    const uint8_t *values = vm->state + vm->offsets[3];
    for (unsigned i = 0; i < 1024; ++i) {
        if (i % 256 == 0) {
            tz_resource_reset(vm);
            level = -2.5f;
            filtered = 0.1f;
            assert(tz_u32(values) == real_bits(level));
        }
        seed = seed * 1664525u + 1013904223u;
        uint8_t in = i % 256 < 30 ? 0 : seed >> 30;
        INT step = SEL_INT(1, NULL, in & 1, -3, 5);
        level = LIMIT_REAL(1, NULL, -32.5f, level + INT_TO_REAL(1, NULL, step) / 2.0f, 32.5f);
        REAL scaled = (in & 2) ? ABS_REAL(1, NULL, level) * 1.25f - 0.5f : -level;
        filtered = (filtered + scaled) / 3.0f;
        INT nearest = REAL_TO_INT(1, NULL, scaled);
        DINT cut = TRUNC__DINT__REAL(1, NULL, scaled);
        uint8_t out;
        assert(tz_resource_scan(vm, i * vm->period_ms, in, &out));
        assert(out == ((scaled > 0.0f) | ((level < -20.0f || level > 20.0f) << 1)));
        assert(tz_u32(values) == real_bits(level));
        assert(tz_u32(values + 4) == real_bits(scaled));
        assert(tz_u32(values + 8) == real_bits(filtered));
        assert(tz_u16(vm->state + vm->offsets[0] + 2) == (uint16_t)nearest);
        assert(tz_u32(vm->state + vm->offsets[1]) == (uint32_t)cut);
    }
}

static void compare_functions(TzResource *vm)
{
    INT sample = 0, peak = 0;
    uint32_t seed = 17;
    for (unsigned i = 0; i < 1024; ++i) {
        seed = seed * 1664525u + 1013904223u;
        uint8_t in = i < 40 ? 0 : i < 90 ? 1 : seed >> 28;
        BOOL advance = in & 1, pick = !!(in & 2), lower = !!(in & 4), upper = !!(in & 8);
        sample = LIMIT_INT(1, NULL, -200, sample + SEL_INT(1, NULL, advance, -7, 11), 200);
        INT magnitude = ABS_INT(1, NULL, sample);
        peak = MAX_INT(1, NULL, 3, -30, MIN_INT(1, NULL, 3, peak + 1, magnitude, 125),
                       SEL_INT(1, NULL, pick, 5, 15));
        INT reversed = LIMIT_INT(1, NULL, 12, sample, -3);
        DINT wide = SEL_DINT(1, NULL, pick, -123456, 234567);
        wide = LIMIT_DINT(1, NULL, 120000, ABS_DINT(1, NULL, wide), 230000);
        TIME elapsed = LIMIT_TIME(1, NULL, time_ms(10),
                                  SEL_TIME(1, NULL, pick, time_ms(5), time_ms(35)), time_ms(30));
        BOOL active = SEL_BOOL(1, NULL, advance, lower, upper);
        BOOL selected = SEL_BOOL(1, NULL, !pick, sample < 0, magnitude >= 20);
        uint8_t out;
        assert(tz_resource_scan(vm, i * vm->period_ms, in, &out));
        assert(out == (active | (magnitude > peak) << 1 |
                       (MIN_INT(1, NULL, 2, sample, 100) == sample) << 2 | selected << 3));
        const uint8_t *words = vm->state + vm->offsets[0];
        assert(tz_u16(words) == (uint16_t)sample);
        assert(tz_u16(words + 2) == (uint16_t)magnitude);
        assert(tz_u16(words + 4) == (uint16_t)peak);
        assert(tz_u16(words + 6) == (uint16_t)reversed);
        assert(tz_u32(vm->state + vm->offsets[1]) == (uint32_t)wide);
        assert(tz_u32(vm->state + vm->offsets[2]) == millis(elapsed));
    }
}

static void compare_mux(TzResource *vm)
{
    for (unsigned i = 0; i < 1024; ++i) {
        uint8_t in = (i * 13u) & 15u, out;
        INT k = in & 3;
        INT result = MUX__INT__INT__INT(1, NULL, k, 4, -11, 27, 100, k + 30);
        DINT wide = MUX__DINT__INT__DINT(1, NULL, k, 4, -90000, 80000, 100000, -70000);
        TIME elapsed = MUX__TIME__INT__TIME(1, NULL, k, 4, time_ms(10), time_ms(20),
                                            time_ms(30), time_ms(40));
        BOOL flag = MUX__BOOL__INT__BOOL(1, NULL, k, 4, 0, !!(in & 4), !(in & 8), 1);
        assert(tz_resource_scan(vm, i * vm->period_ms, in, &out));
        assert(out == (flag | (result > 0) << 1 | (wide > 90000) << 2 | (millis(elapsed) >= 30) << 3));
        assert(tz_u16(vm->state + vm->offsets[0] + 2) == (uint16_t)result);
        assert(tz_u32(vm->state + vm->offsets[1]) == (uint32_t)wide);
        assert(tz_u32(vm->state + vm->offsets[2]) == millis(elapsed));
    }
}

int main(int argc, char **argv)
{
    uint8_t image[TZ_RESOURCE_MAX_IMAGE], state[TZ_RESOURCE_MAX_STATE];
    size_t size = fread(image, 1, sizeof image, stdin);
    TzResource vm;
    assert(tz_resource_load(&vm, image, size, 8, 8, state, sizeof state) == TZ_RES_OK);
    if (argc == 2 && !strcmp(argv[1], "bistable")) {
        compare_bistable(&vm);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "bits")) {
        compare_bits(&vm);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "math")) {
        compare_math(&vm);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "real")) {
        compare_real(&vm);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "functions")) {
        compare_functions(&vm);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "mux")) {
        compare_mux(&vm);
        return 0;
    }
    bool repeated = argc == 2 && !strcmp(argv[1], "repeated");
    assert(repeated || argc == 3);
    TON on = {0};
    TOF off = {0};
    TP pulse = {0};
    CTU up = {0};
    CTD down = {0};
    CTUD both = {0};
    TON_init__(&on, 0);
    TOF_init__(&off, 0);
    TP_init__(&pulse, 0);
    CTU_init__(&up, 0);
    CTD_init__(&down, 0);
    CTUD_init__(&both, 0);
    int pt = repeated ? 30 : atoi(argv[1]);
    int pv = repeated ? 3 : atoi(argv[2]);
    /* Trigger, skip calls during timing, hold, rearm, count to saturation,
     * simultaneous edges, reset plus load, then vary all five inputs. */
    const uint8_t prefix[] = {16,17,17,0,1,17,17,16,16,16,16,16,17,16,17,16,17,16,
                              19,16,28,24,18,18,16,18,16,18,16,19,20};
    uint32_t seed = 1;
    for (unsigned i = 0; i < 1024; ++i) {
        seed = seed * 1664525u + 1013904223u;
        uint8_t in = i < sizeof prefix ? prefix[i] : seed >> 27;
        if (repeated && i >= sizeof prefix) in = seed >> 26;
        unsigned now = i * vm.period_ms;
        __CURRENT_TIME = time_ms(now);
        for (int call = 0; call <= repeated; ++call) {
            if (!(in & (16 << call))) continue;
            on.PT.value = off.PT.value = pulse.PT.value = time_ms(call ? 10 : pt);
            up.PV.value = down.PV.value = both.PV.value = call ? 1 : pv;
            on.IN.value = off.IN.value = pulse.IN.value = up.CU.value = both.CU.value = !!(in & (call ? 2 : 1));
            down.CD.value = both.CD.value = !!(in & (call ? 1 : 2));
            up.R.value = both.R.value = !!(in & 4);
            down.LD.value = both.LD.value = !!(in & 8);
            TON_body__(&on);
            TOF_body__(&off);
            TP_body__(&pulse);
            CTU_body__(&up);
            CTD_body__(&down);
            CTUD_body__(&both);
        }
        uint8_t out;
        /* Virtual clock wraps in the first active timing interval. */
        assert(tz_resource_scan(&vm, UINT32_MAX - 24u + now, in, &out));
        assert(out == (on.Q.value | off.Q.value << 1 | pulse.Q.value << 2 |
                       up.Q.value << 3 | down.Q.value << 4 | both.QU.value << 5 | both.QD.value << 6));
        const uint8_t *et = state + vm.offsets[2], *cv = state + vm.offsets[0] - 2 * vm.counters;
        assert(tz_u32(et) == millis(on.ET.value));
        assert(tz_u32(et + 4) == millis(off.ET.value));
        assert(tz_u32(et + 8) == millis(pulse.ET.value));
        assert(tz_u16(cv) == up.CV.value);
        assert(tz_u16(cv + 2) == down.CV.value);
        assert(tz_u16(cv + 4) == both.CV.value);
        if (repeated) {
            const uint8_t *presets = state + vm.offsets[0];
            assert(tz_u16(presets) == up.PV.value);
            assert(tz_u16(presets + 2) == down.PV.value);
            assert(tz_u16(presets + 4) == both.PV.value);
            assert(tz_u32(et + 12) == millis(on.PT.value));
            assert(tz_u32(et + 16) == millis(off.PT.value));
            assert(tz_u32(et + 20) == millis(pulse.PT.value));
        }
    }
    return 0;
}
