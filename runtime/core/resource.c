#include "tizi_resource.h"
#include "tizi_wire.h"

enum {
    LD = 1, LDN, AND, ANDN, OR, ORN, XOR, ST, NOT, TON, END = 255
};
enum { Q, M, ACTIVE, DONE, START };

/* Every instruction advances the cursor. No branches, dynamic allocations
 * or host pointers in the image. Each timer may be invoked once per scan. */
static bool valid_code(const TzResource *vm)
{
    uint8_t used = 0;
    const uint8_t *p = vm->code, *end = p + vm->code_size;
    if (p == end || (*p != LD && *p != LDN)) return false;
    while (p < end) {
        uint8_t op = *p++;
        if (op == END) return p == end;
        if (op == NOT) continue;
        if (p == end) return false;
        uint8_t arg = *p++;
        if (op == TON) {
            if (arg >= vm->timers || (used & (1u << arg)) || end - p < 4 ||
                tz_u32(p) > INT32_MAX) return false;
            used |= (uint8_t)(1u << arg);
            p += 4;
        } else {
            if (op < LD || op > ST || arg >= 24) return false;
            if (arg < 8 && (op == ST || arg >= vm->inputs)) return false;
            if (arg >= 8 && arg < 16 && arg - 8 >= vm->outputs) return false;
        }
    }
    return false;
}

TzResourceResult tz_resource_load(TzResource *vm, const uint8_t *image, size_t size,
                                  uint8_t di_count, uint8_t do_count,
                                  uint8_t *state, size_t capacity)
{
    if (!vm || !image || !state || size < TZ_RESOURCE_HEADER + 4 || size > TZ_RESOURCE_MAX_IMAGE ||
        memcmp(image, TZ_RESOURCE_MAGIC, 4) || tz_u32(image + 8) != size) return TZ_RES_FORMAT;
    if (tz_crc(image, size - 4) != tz_u32(image + size - 4)) return TZ_RES_CRC;
    if (image[4] != 1 || image[5] != 1 || tz_u16(image + 18)) return TZ_RES_VERSION;

    TzResource candidate = {
        .code = image + TZ_RESOURCE_HEADER, .code_size = size - TZ_RESOURCE_HEADER - 4,
        .state = state, .period_ms = tz_u16(image + 6), .state_size = tz_u16(image + 16),
        .inputs = image[12], .outputs = image[13], .timers = image[14], .initial_memory = image[15]
    };
    if (!candidate.period_ms || candidate.inputs > 8 || candidate.outputs > 8 ||
        candidate.timers > TZ_RESOURCE_MAX_TIMERS ||
        candidate.state_size != START + 4u * candidate.timers) return TZ_RES_FORMAT;
    if (candidate.inputs > di_count || candidate.outputs > do_count ||
        candidate.state_size > capacity) return TZ_RES_CAPACITY;
    if (!valid_code(&candidate)) return TZ_RES_CODE;
    *vm = candidate;
    tz_resource_reset(vm);
    return TZ_RES_OK;
}

void tz_resource_reset(TzResource *vm)
{
    memset(vm->state, 0, vm->state_size);
    vm->state[M] = vm->initial_memory;
}

static bool on_delay(uint8_t *state, uint8_t id, bool in, uint32_t now, uint32_t preset)
{
    uint8_t mask = (uint8_t)(1u << id);
    uint8_t *start = state + START + 4u * id;
    if (!in) {
        state[ACTIVE] &= (uint8_t)~mask;
        state[DONE] &= (uint8_t)~mask;
        return false;
    }
    if (!(state[ACTIVE] & mask)) {
        state[ACTIVE] |= mask;
        tz_p32(start, now);
    }
    /* Unsigned elapsed time tolerates wrap. Latch Q until IN drops. */
    if (now - tz_u32(start) >= preset) state[DONE] |= mask;
    return (state[DONE] & mask) != 0;
}

bool tz_resource_scan(TzResource *vm, uint32_t logical_ms, uint8_t inputs, uint8_t *outputs)
{
    if (!vm || !vm->code || !outputs) return false;
    const uint8_t *p = vm->code, *end = p + vm->code_size;
    uint8_t *state = vm->state;
    bool acc = false;
    while (p < end) {
        uint8_t op = *p++;
        if (op == END) {
            *outputs = state[Q];
            return true;
        }
        if (op == NOT) {
            acc = !acc;
            continue;
        }
        uint8_t arg = *p++;
        if (op == TON) {
            acc = on_delay(state, arg, acc, logical_ms, tz_u32(p));
            p += 4;
            continue;
        }
        uint8_t mask = (uint8_t)(1u << (arg & 7));
        uint8_t *area = arg < 8 ? &inputs : &state[arg < 16 ? Q : M];
        bool bit = (*area & mask) != 0;
        switch (op) {
        case LD:   acc = bit; break;
        case LDN:  acc = !bit; break;
        case AND:  acc = acc && bit; break;
        case ANDN: acc = acc && !bit; break;
        case OR:   acc = acc || bit; break;
        case ORN:  acc = acc || !bit; break;
        case XOR:  acc = acc != bit; break;
        case ST:
            if (acc) *area |= mask;
            else *area &= (uint8_t)~mask;
            break;
        default: return false;
        }
    }
    return false;
}
