#include "tizi_resource.h"
#include "tizi_wire.h"

enum {
    LD = 1, LDN, AND, ANDN, OR, ORN, XOR, ST, NOT, TON, TOF, TP,
    R_TRIG, F_TRIG, CTU, CTD, IF, ELSE, END_IF,
    LOAD = 32, STORE, ADD, SUB, MUL, DIV, EQ, NE, LT, LE, GT, GE, END = 255
};
enum { Q, M, ACTIVE, DONE, START };
enum { INT16_SLOT, INT32_SLOT, TIME_SLOT, BOOLEAN, EMPTY };
enum { LITERAL = 128, DEPTH_LIMIT = 8 };

static bool valid_bit(const TzResource *vm, uint8_t arg)
{
    if (arg < 8) return arg < vm->inputs;
    if (arg < 16) return arg - 8 < vm->outputs;
    return arg < 24;
}

static bool claim(uint8_t *used, uint8_t id, uint8_t limit)
{
    if (id >= limit || (*used & (1u << id))) return false;
    *used |= (uint8_t)(1u << id);
    return true;
}

/* Validate all paths in a single pass. Each skip must land immediately
 * after its paired delimiter. Neither arm may inherit a stale accumulator. */
static bool valid_code(const TzResource *vm, bool extended)
{
    uint8_t timers = 0, counters = 0, edges = 0, type = EMPTY;
    uint16_t target[DEPTH_LIMIT];
    bool has_else[DEPTH_LIMIT];
    unsigned depth = 0;
    const uint8_t *p = vm->code, *end = p + vm->code_size;
    if (p == end || (*p != LD && *p != LDN && *p != LOAD)) return false;
    while (p < end) {
        uint8_t op = *p++;
        if (op == END) return !depth && p == end;
        if (!extended && op > TON) return false;
        if (op == IF || op == ELSE || op == END_IF) {
            if (op == IF) {
                if (depth == DEPTH_LIMIT || type != BOOLEAN) return false;
                has_else[depth++] = false;
            } else {
                unsigned after = (unsigned)(p - vm->code) + (op == ELSE ? 2u : 0u);
                if (!depth || target[depth-1] != after) return false;
                if (op == END_IF) depth--;
                else {
                    if (has_else[depth-1]) return false;
                    has_else[depth-1] = true;
                }
            }
            if (op != END_IF) {
                if (end - p < 2) return false;
                target[depth-1] = tz_u16(p);
                p += 2;
            }
            type = EMPTY;
            continue;
        }
        if (op == NOT) {
            if (type != BOOLEAN) return false;
            continue;
        }
        if (p == end) return false;
        uint8_t arg = *p++;
        if (op >= LOAD && op <= GE) {
            unsigned bank = (arg & 127u) >> 3;
            if (bank > TIME_SLOT || (op != LOAD && type != bank)) return false;
            if (arg & LITERAL) {
                unsigned width = bank == INT16_SLOT ? 2 : 4;
                if ((arg & 7) || op == STORE || (size_t)(end - p) < width) return false;
                p += width;
            } else if ((arg & 7) >= vm->slots[bank]) return false;
            if (bank == TIME_SLOT && (op == MUL || op == DIV)) return false;
            type = op >= EQ ? BOOLEAN : bank;
            continue;
        }
        if (op == LD || op == LDN) type = BOOLEAN;
        if (type != BOOLEAN) return false;
        if (op >= TON && op <= TP) {
            if (!claim(&timers, arg, vm->timers) || end - p < 4 || tz_u32(p) > INT32_MAX) return false;
            p += 4;
        } else if (op == R_TRIG || op == F_TRIG) {
            if (!claim(&edges, arg, 8)) return false;
        } else if (op == CTU || op == CTD) {
            if (!claim(&counters, arg, vm->counters) || end - p < 3 ||
                !valid_bit(vm, p[0]) || tz_u16(p+1) > INT16_MAX) return false;
            p += 3;
        } else if (op < LD || op > ST || !valid_bit(vm, arg) || (op == ST && arg < 8)) return false;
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
    bool extended = image[5] == 2;
    if (image[4] != 1 || (!extended && (image[5] != 1 || tz_u16(image + 18)))) return TZ_RES_VERSION;

    TzResource candidate = {
        .code = image + TZ_RESOURCE_HEADER, .code_size = size - TZ_RESOURCE_HEADER - 4,
        .state = state, .period_ms = tz_u16(image + 6), .state_size = tz_u16(image + 16),
        .inputs = image[12], .outputs = image[13], .timers = image[14], .initial_memory = image[15],
        .slots = {image[18] & 15, image[18] >> 4, image[19] & 15}, .counters = image[19] >> 4
    };
    if (!candidate.period_ms || candidate.inputs > 8 || candidate.outputs > 8 ||
        candidate.timers > TZ_RESOURCE_MAX_TIMERS || candidate.counters > 8) return TZ_RES_FORMAT;
    unsigned offset = START + 4u * candidate.timers;
    if (extended) offset += 2 + 2u * candidate.counters;
    for (unsigned i = 0; i < 3; ++i) {
        if (candidate.slots[i] > 8) return TZ_RES_FORMAT;
        candidate.offsets[i] = (uint8_t)offset;
        offset += candidate.slots[i] * (i == INT16_SLOT ? 2u : 4u);
    }
    if (offset != candidate.state_size) return TZ_RES_FORMAT;
    if (candidate.inputs > di_count || candidate.outputs > do_count ||
        candidate.state_size > capacity) return TZ_RES_CAPACITY;
    if (!valid_code(&candidate, extended)) return TZ_RES_CODE;
    *vm = candidate;
    tz_resource_reset(vm);
    return TZ_RES_OK;
}

void tz_resource_reset(TzResource *vm)
{
    memset(vm->state, 0, vm->state_size);
    vm->state[M] = vm->initial_memory;
}

static void set_bit(uint8_t *area, uint8_t mask, bool value)
{
    if (value) *area |= mask;
    else *area &= (uint8_t)~mask;
}

static bool read_bit(const uint8_t *state, uint8_t inputs, uint8_t arg)
{
    uint8_t area = arg < 8 ? inputs : state[arg < 16 ? Q : M];
    return (area & (1u << (arg & 7))) != 0;
}

static bool rising(uint8_t *history, uint8_t id, bool in)
{
    uint8_t mask = (uint8_t)(1u << id);
    bool result = in && !(*history & mask);
    set_bit(history, mask, in);
    return result;
}

static bool timer(uint8_t op, uint8_t *s, uint8_t id, bool in, uint32_t now, uint32_t pt)
{
    uint8_t mask = (uint8_t)(1u << id);
    uint8_t *start = s + START + 4u * id;
    bool active = s[ACTIVE] & mask, done = s[DONE] & mask;
    /* The two flags encode idle, timing and latched/armed states.
     * TOF arms on high. TP requires a low after expiry before retrigger. */
    if (op == TOF) {
        if (in) {
            active = false;
            done = true;
        } else if (done) {
            tz_p32(start, now);
            active = true;
            done = false;
        } else if (active && now - tz_u32(start) >= pt) active = false;
    } else if (op == TP) {
        if (!active && !done && in) {
            tz_p32(start, now);
            active = true;
        } else if (active && now - tz_u32(start) >= pt) {
            active = false;
            done = true;
        }
        if (!in) done = false;
    } else if (!in) {
        active = done = false;
    } else {
        if (!active) tz_p32(start, now);
        active = true;
        if (now - tz_u32(start) >= pt) done = true;
    }
    set_bit(s + ACTIVE, mask, active);
    set_bit(s + DONE, mask, done);
    if (op == TOF) return in || active;
    return op == TP ? active : done;
}

/* Explicit sign extension, checked intermediates, no signed overflow. */
static bool numeric(uint8_t op, uint8_t arg, TzResource *vm, const uint8_t **cursor, int32_t *acc)
{
    unsigned bank = (arg & 127u) >> 3;
    bool small = bank == INT16_SLOT;
    unsigned width = small ? 2u : 4u;
    uint8_t *slot = vm->state + vm->offsets[bank] + (arg & 7) * width;
    if (op == STORE) {
        if (small) tz_p16(slot, (uint16_t)*acc);
        else tz_p32(slot, (uint32_t)*acc);
        return true;
    }
    const uint8_t *src = slot;
    if (arg & LITERAL) {
        src = *cursor;
        *cursor += width;
    }
    int64_t b = small ? tz_u16(src) : tz_u32(src);
    if (b > (small ? INT16_MAX : INT32_MAX)) b -= INT64_C(1) << (8 * width);
    int64_t a = *acc;
    switch (op) {
    case LOAD: a = b; break;
    case ADD: a += b; break;
    case SUB: a -= b; break;
    case MUL: a *= b; break;
    case DIV: if (!b) return false; a /= b; break;
    case EQ: a = a == b; break;
    case NE: a = a != b; break;
    case LT: a = a < b; break;
    case LE: a = a <= b; break;
    case GT: a = a > b; break;
    case GE: a = a >= b; break;
    default: return false;
    }
    if (a < (small ? INT16_MIN : INT32_MIN) || a > (small ? INT16_MAX : INT32_MAX)) return false;
    *acc = (int32_t)a;
    return true;
}

bool tz_resource_scan(TzResource *vm, uint32_t logical_ms, uint8_t inputs, uint8_t *outputs)
{
    if (!vm || !vm->code || !outputs) return false;
    const uint8_t *p = vm->code, *end = p + vm->code_size;
    uint8_t *state = vm->state, *history = state + START + 4u * vm->timers;
    int32_t acc = 0;
    while (p < end) {
        uint8_t op = *p++;
        if (op == END) {
            *outputs = state[Q];
            return true;
        }
        if (op == IF || op == ELSE) {
            p = (op == ELSE || !acc) ? vm->code + tz_u16(p) : p + 2;
            continue;
        }
        if (op == END_IF) continue;
        if (op == NOT) {
            acc = !acc;
            continue;
        }
        uint8_t arg = *p++;
        if (op >= LOAD) {
            if (!numeric(op, arg, vm, &p, &acc)) return false;
        } else if (op >= TON && op <= TP) {
            acc = timer(op, state, arg, acc, logical_ms, tz_u32(p));
            p += 4;
        } else if (op == R_TRIG || op == F_TRIG) {
            acc = rising(history, arg, op == R_TRIG ? acc : !acc);
        } else if (op == CTU || op == CTD) {
            bool pulse = rising(history + 1, arg, acc);
            uint8_t *cv = history + 2 + arg * 2;
            uint16_t value = tz_u16(cv), preset = tz_u16(p + 1);
            if (read_bit(state, inputs, *p)) value = op == CTU ? 0 : preset;
            else if (pulse && op == CTU && value < preset) value++;
            else if (pulse && op == CTD && value) value--;
            tz_p16(cv, value);
            acc = op == CTU ? value >= preset : value == 0;
            p += 3;
        } else {
            bool bit = read_bit(state, inputs, arg);
            switch (op) {
            case LD:   acc = bit; break;
            case LDN:  acc = !bit; break;
            case AND:  acc = acc && bit; break;
            case ANDN: acc = acc && !bit; break;
            case OR:   acc = acc || bit; break;
            case ORN:  acc = acc || !bit; break;
            case XOR:  acc = acc != bit; break;
            case ST:   set_bit(state + (arg < 16 ? Q : M), 1u << (arg & 7), acc); break;
            default: return false;
            }
        }
    }
    return false;
}
