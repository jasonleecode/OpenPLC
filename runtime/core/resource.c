#include "tizi_resource.h"
#include "tizi_wire.h"
#include <float.h>
#ifdef TZ_RESOURCE_NO_MATH
#define TZ_INSTRUCTION_VERSION 6
#else
#include <math.h>
#define TZ_INSTRUCTION_VERSION 13
#endif

_Static_assert(sizeof(float) == 4 && FLT_RADIX == 2 && FLT_MANT_DIG == 24 && FLT_MAX_EXP == 128,
               "UCODE REAL requires binary32");

enum {
    LD = 1, LDN, AND, ANDN, OR, ORN, XOR, ST, NOT, TON, TOF, TP,
    R_TRIG, F_TRIG, CTU, CTD, IF, ELSE, END_IF,
    TON_ET, TOF_ET, TP_ET, CTUD, SELECT_BIT, MUX_BIT,
    LOAD = 32, STORE, ADD, SUB, MUL, DIV, EQ, NE, LT, LE, GT, GE,
    MIN_VALUE, MAX_VALUE, ABS_INT, ABS_DINT, SELECT_VALUE, LIMIT_VALUE, MUX_VALUE,
    ABS_REAL, INT_TO_REAL, DINT_TO_REAL, REAL_TO_INT, REAL_TO_DINT, INT_TO_DINT, DINT_TO_INT,
    TRUNC_INT, TRUNC_DINT, NEG_REAL, SQRT_REAL, SIN_REAL, COS_REAL, EXP_REAL,
    BIT_AND, BIT_OR, BIT_XOR,
    /* Four contiguous variants per operation, ordered BOOL, BYTE, WORD, DWORD. */
    SHIFT_LEFT = 68, SHIFT_RIGHT = 72, ROTATE_LEFT = 76, ROTATE_RIGHT = 80,
    MOD_VALUE = 84, CAST_VALUE, TRUNC_EXT, ABS_SINT, END = 255
};
enum { Q, M, ACTIVE, DONE, START };
enum { INT16_SLOT, INT32_SLOT, TIME_SLOT, REAL_SLOT, BYTE_SLOT, WORD_SLOT, DWORD_SLOT,
       SINT_SLOT, USINT_SLOT, UINT_SLOT, UDINT_SLOT, BOOLEAN, EMPTY };
enum { CV_BANK = 3, REAL_BANK = 4, LITERAL = 128, DEPTH_LIMIT = 8 };

static const uint8_t slot_width[] = {2, 4, 4, 4, 1, 2, 4, 1, 1, 2, 4};
_Static_assert(sizeof slot_width == TZ_RESOURCE_BANKS, "slot width table");

static bool integer_type(unsigned type)
{
    return type <= INT32_SLOT || (type >= SINT_SLOT && type <= UDINT_SLOT);
}

static bool unsigned_type(unsigned type)
{
    return type >= BYTE_SLOT && type != SINT_SLOT;
}

/* Wire bank 3 is reserved for counter outputs, outside the slot arrays. */
static unsigned slot_type(unsigned bank)
{
    if (bank == CV_BANK) return INT16_SLOT;
    return bank >= REAL_BANK ? bank - 1 : bank;
}

static bool is_shift(uint8_t op)
{
    return op >= SHIFT_LEFT && op < ROTATE_RIGHT + 4;
}

static bool finite_real(uint32_t bits)
{
    return (bits & 0x7f800000u) != 0x7f800000u;
}

static bool valid_bit(const TzResource *vm, uint8_t arg)
{
    if (arg < 8) return arg < vm->inputs;
    if (arg < 16) return arg - 8 < vm->outputs;
    return arg < 24 || (arg >= 32 && arg - 24 < vm->memory_bits);
}

static bool claim(uint8_t *used, uint8_t id, uint8_t limit)
{
    if (id >= limit || (*used & (1u << id))) return false;
    *used |= (uint8_t)(1u << id);
    return true;
}

/* v13 uses previously unused operand codes 96..106 plus a slot index. */
static bool wide_slot(uint8_t arg)
{
    return arg >= 96 && arg < 96 + TZ_RESOURCE_BANKS;
}

static unsigned operand_bank(uint8_t arg)
{
    if (!wide_slot(arg)) return (arg & 127u) >> 3;
    unsigned type = arg - 96u;
    return type + (type >= REAL_SLOT);
}

/* Return the operand type and skip its literal payload, or EMPTY on error. */
static uint8_t number_type(const TzResource *vm, uint8_t version, uint8_t op, uint8_t arg,
                           const uint8_t **p, const uint8_t *end)
{
    unsigned bank = operand_bank(arg);
    if (wide_slot(arg)) {
        unsigned type = arg - 96u;
        if (version < 13 || *p == end || **p < 8 || **p >= vm->slot_counts[type]) return EMPTY;
        ++*p;
        return (uint8_t)type;
    }
    if (bank == CV_BANK) {
        if (version < 3 || (arg & LITERAL) || op == STORE || (arg & 7) >= vm->counters)
            return EMPTY;
        return INT16_SLOT;
    }
    bank = slot_type(bank);
    if (bank > UDINT_SLOT || (bank >= SINT_SLOT && version < 12) || (bank >= BYTE_SLOT && version < 8) ||
        (bank == REAL_SLOT && version < 6)) return EMPTY;
    if (arg & LITERAL) {
        unsigned width = slot_width[bank];
        if ((arg & 7) || op == STORE || (size_t)(end - *p) < width) return EMPTY;
        if (bank == REAL_SLOT && !finite_real(tz_u32(*p))) return EMPTY;
        *p += width;
    } else if ((arg & 7) >= vm->slot_counts[bank]) return EMPTY;
    return (uint8_t)bank;
}

/* Validate all paths in a single pass. Each skip must land immediately
 * after its paired delimiter. Neither arm may inherit a stale accumulator. */
static bool valid_code(const TzResource *vm, uint8_t version)
{
    /* One byte per instance: block opcode and the three-bit ET/CD slot. */
    uint8_t timers[8] = {0}, counters[8] = {0}, edges = 0, type = EMPTY;
    uint8_t elapsed = 0, time_writes = vm->retain ? vm->retain[1 + TIME_SLOT] : 0;
    uint8_t triggers[2] = {0};
    uint16_t target[DEPTH_LIMIT];
    bool has_else[DEPTH_LIMIT];
    unsigned depth = 0;
    const uint8_t *p = vm->code, *end = p + vm->code_size;
    if (p == end || (*p != LD && *p != LDN && *p != LOAD)) return false;
    while (p < end) {
        uint8_t op = *p++;
        if (op == END) return !depth && p == end && !(elapsed & time_writes);
        if (version == 1 && op > TON) return false;
        if (version < 3 && op >= TON_ET && op <= CTUD) return false;
        if (version < 4 && (op == SELECT_BIT || op > GE)) return false;
        if (op == MUX_BIT || op == MUX_VALUE) {
            if (version < 5 || p == end || (type != INT16_SLOT && type != INT32_SLOT)) return false;
            uint8_t count = *p++;
            if (!count) return false;
            type = EMPTY;
            for (unsigned i = 0; i < count; ++i) {
                if (p == end) return false;
                uint8_t arg = *p++;
                if (op == MUX_BIT) {
                    if (!valid_bit(vm, arg) && arg != 24 && arg != 25) return false;
                    type = BOOLEAN;
                } else {
                    uint8_t kind = number_type(vm, version, op, arg, &p, end);
                    if (kind == EMPTY || (i && type != kind)) return false;
                    type = kind;
                }
            }
            continue;
        }
        if (is_shift(op)) {
            static const uint8_t types[] = {BOOLEAN, BYTE_SLOT, WORD_SLOT, DWORD_SLOT};
            if (version < 10 || p == end || type != types[op & 3]) return false;
            uint8_t arg = *p++;
            uint8_t count = number_type(vm, version, op, arg, &p, end);
            if (count != INT16_SLOT && count != INT32_SLOT) return false;
            if ((arg & LITERAL) && (p[-1] & 0x80)) return false;
            continue;
        }
        if (op >= SQRT_REAL && op <= EXP_REAL) {
            if (version < 7 || type != REAL_SLOT) return false;
            continue;
        }
        if (op >= ABS_REAL && op <= NEG_REAL) {
            static const uint8_t signature[][2] = {
                {REAL_SLOT, REAL_SLOT}, {INT16_SLOT, REAL_SLOT}, {INT32_SLOT, REAL_SLOT},
                {REAL_SLOT, INT16_SLOT}, {REAL_SLOT, INT32_SLOT}, {INT16_SLOT, INT32_SLOT},
                {INT32_SLOT, INT16_SLOT}, {REAL_SLOT, INT16_SLOT}, {REAL_SLOT, INT32_SLOT},
                {REAL_SLOT, REAL_SLOT}
            };
            if (version < 6 || type != signature[op - ABS_REAL][0]) return false;
            type = signature[op - ABS_REAL][1];
            continue;
        }
        if (op == CAST_VALUE || op == TRUNC_EXT) {
            if (version < 12 || p == end) return false;
            uint8_t signature = *p++, from = signature >> 4, to = signature & 15;
            if (type != from || from > UDINT_SLOT || to > UDINT_SLOT ||
                from == TIME_SLOT || to == TIME_SLOT ||
                (!integer_type(from) && !integer_type(to))) return false;
            if (op == TRUNC_EXT && (from != REAL_SLOT || to < SINT_SLOT)) return false;
            type = to;
            continue;
        }
        if (op == ABS_SINT) {
            if (version < 12 || type != SINT_SLOT) return false;
            continue;
        }
        if (op == ABS_INT || op == ABS_DINT) {
            if (type != (op == ABS_INT ? INT16_SLOT : INT32_SLOT)) return false;
            continue;
        }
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
        if (op == SELECT_BIT || op == SELECT_VALUE) {
            if (p == end || !valid_bit(vm, arg)) return false;
            arg = *p++;
            if (op == SELECT_BIT) {
                if (type != BOOLEAN || !valid_bit(vm, arg)) return false;
                continue;
            }
        }
        bool bitwise = op >= BIT_AND && op <= BIT_XOR;
        if (op == MOD_VALUE && (version < 11 || !integer_type(type)))
            return false;
        if ((op >= LOAD && op <= LIMIT_VALUE) || bitwise || op == MOD_VALUE) {
            uint8_t bank = number_type(vm, version, op, arg, &p, end);
            if (bank == EMPTY || (op != LOAD && type != bank)) return false;
            bool bits = bank >= BYTE_SLOT && bank <= DWORD_SLOT;
            if (bitwise && !bits) return false;
            if (bits && op >= ADD && op <= DIV) return false;
            if (op == LIMIT_VALUE) {
                if (p == end) return false;
                uint8_t upper = *p++;
                if (number_type(vm, version, op, upper, &p, end) != bank) return false;
            }
            if (bank == TIME_SLOT && op == STORE && !wide_slot(arg)) time_writes |= (uint8_t)(1u << (arg & 7));
            if (bank == TIME_SLOT && (op == MUL || op == DIV)) return false;
            type = (op >= EQ && op <= GE) ? BOOLEAN : bank;
            continue;
        }
        if (op == LD || op == LDN) type = BOOLEAN;
        if (type != BOOLEAN) return false;
        if ((op >= TON && op <= TP) || (op >= TON_ET && op <= TP_ET)) {
            if (arg >= vm->timers || end - p < 4 || tz_u32(p) > INT32_MAX) return false;
            p += 4;
            uint8_t tag = (uint8_t)(op << 3);
            if (op >= TON_ET) {
                if (p == end || *p >= 8 || *p >= vm->slot_counts[TIME_SLOT]) return false;
                if (!timers[arg] && !claim(&elapsed, *p, vm->slot_counts[TIME_SLOT])) return false;
                tag |= *p++;
            }
            if (timers[arg] && (version < 5 || op < TON_ET || timers[arg] != tag)) return false;
            timers[arg] = tag;
        } else if (op == R_TRIG || op == F_TRIG) {
            /* In v3 only calls of the same trigger type can share history.
             * CTUD owns its CD bit exclusively, regardless of call order. */
            if (arg >= 8) return false;
            uint8_t *same_type = &triggers[op - R_TRIG];
            uint8_t mask = (uint8_t)(1u << arg);
            if (!claim(&edges, arg, 8) && (version < 3 || !(*same_type & mask))) return false;
            *same_type |= mask;
        } else if (op == CTU || op == CTD || op == CTUD) {
            if (arg >= vm->counters) return false;
            uint8_t tag = (uint8_t)(op << 3);
            if (op == CTUD) {
                if (end - p < 6 || p[0] >= 8 || !valid_bit(vm, p[1]) || !valid_bit(vm, p[2])) return false;
                if (!counters[arg] && !claim(&edges, p[0], 8)) return false;
                tag |= p[0];
                p += 3;
            }
            if (counters[arg] && (version < 5 || counters[arg] != tag)) return false;
            counters[arg] = tag;
            if (end - p < 3 || !valid_bit(vm, p[0]) || tz_u16(p+1) > INT16_MAX) return false;
            p += 3;
        } else if (op < LD || op > ST || !valid_bit(vm, arg) || (op == ST && arg < 8)) return false;
    }
    return false;
}

uint8_t tz_resource_instruction_version(void)
{
    return TZ_INSTRUCTION_VERSION;
}

/* v12 appends four masks after the original masks and 16-byte layout ID. */
static uint8_t retain_mask(const TzResource *vm, unsigned bank)
{
    if (bank < SINT_SLOT) return vm->retain[bank + 1];
    if (vm->retain_size == TZ_RETAIN_DESCRIPTOR) return 0;
    return vm->retain[TZ_RETAIN_DESCRIPTOR + bank - SINT_SLOT];
}

TzResourceResult tz_resource_load(TzResource *vm, const uint8_t *image, size_t size,
                                  uint8_t di_count, uint8_t do_count,
                                  uint8_t *state, size_t capacity)
{
    if (!vm || !image || !state || size < TZ_RESOURCE_HEADER + 4 || size > TZ_RESOURCE_MAX_IMAGE ||
        memcmp(image, TZ_RESOURCE_MAGIC, 4) || tz_u32(image + 8) != size) return TZ_RES_FORMAT;
    if (tz_crc(image, size - 4) != tz_u32(image + size - 4)) return TZ_RES_CRC;
    bool extended = image[5] >= 2 && image[5] <= TZ_INSTRUCTION_VERSION;
    if (image[4] != TZ_RESOURCE_FORMAT || (!extended && (image[5] != 1 || tz_u16(image + 18)))) return TZ_RES_VERSION;

    TzResource candidate = {
        .code = image + TZ_RESOURCE_HEADER, .code_size = size - TZ_RESOURCE_HEADER - 4,
        .state = state, .period_ms = tz_u16(image + 6), .state_size = tz_u16(image + 16),
        .inputs = image[12], .outputs = image[13], .timers = image[14], .initial_memory = image[15],
        .slot_counts = {image[18] & 15, image[18] >> 4, image[19] & 15}, .counters = image[19] >> 4
    };
    if (image[5] >= 6) {
        candidate.slot_counts[REAL_SLOT] = candidate.timers >> 4;
        candidate.timers &= 15;
    }
    if (image[5] >= 8) {
        if (candidate.code_size < 2 || (candidate.code[1] & 0xf0)) return TZ_RES_FORMAT;
        candidate.slot_counts[BYTE_SLOT] = candidate.code[0] & 15;
        candidate.slot_counts[WORD_SLOT] = candidate.code[0] >> 4;
        candidate.slot_counts[DWORD_SLOT] = candidate.code[1];
        candidate.code += 2;
        candidate.code_size -= 2;
    }
    if (image[5] >= 9) {
        if (candidate.code_size < TZ_RETAIN_DESCRIPTOR) return TZ_RES_FORMAT;
        candidate.retain = candidate.code;
        candidate.retain_size = TZ_RETAIN_DESCRIPTOR;
        candidate.code += TZ_RETAIN_DESCRIPTOR;
        candidate.code_size -= TZ_RETAIN_DESCRIPTOR;
    }
    if (image[5] >= 12) {
        if (candidate.code_size < 6) return TZ_RES_FORMAT;
        if (tz_u32(candidate.code)) candidate.retain_size = TZ_RETAIN_EXTENDED;
        candidate.slot_counts[SINT_SLOT] = candidate.code[4] & 15;
        candidate.slot_counts[USINT_SLOT] = candidate.code[4] >> 4;
        candidate.slot_counts[UINT_SLOT] = candidate.code[5] & 15;
        candidate.slot_counts[UDINT_SLOT] = candidate.code[5] >> 4;
        candidate.code += 6;
        candidate.code_size -= 6;
    }
    if (image[5] >= 13) {
        if (candidate.code_size < TZ_RESOURCE_BANKS + 1) return TZ_RES_FORMAT;
        for (unsigned i = 0; i < TZ_RESOURCE_BANKS; ++i) {
            unsigned n = *candidate.code++;
            if (n > 64 || candidate.slot_counts[i] != (n > 8 ? 8 : n)) return TZ_RES_FORMAT;
            candidate.slot_counts[i] = (uint8_t)n;
        }
        candidate.memory_bits = *candidate.code++;
        if (candidate.memory_bits > 128) return TZ_RES_FORMAT;
        candidate.code_size -= TZ_RESOURCE_BANKS + 1;
    }
    if (!candidate.period_ms || candidate.inputs > 8 || candidate.outputs > 8 ||
        candidate.timers > TZ_RESOURCE_MAX_TIMERS || candidate.counters > 8) return TZ_RES_FORMAT;
    unsigned offset = START + 4u * candidate.timers;
    if (extended) offset += 2 + 2u * candidate.counters;
    for (unsigned i = 0; i < TZ_RESOURCE_BANKS; ++i) {
        if (image[5] < 13 && candidate.slot_counts[i] > 8) return TZ_RES_FORMAT;
        if (candidate.retain && candidate.slot_counts[i] < 8 && (retain_mask(&candidate, i) >> candidate.slot_counts[i]))
            return TZ_RES_FORMAT;
        candidate.offsets[i] = (uint8_t)offset;
        offset += candidate.slot_counts[i] * slot_width[i];
    }
    if (candidate.memory_bits > 8) offset += (candidate.memory_bits - 1u) / 8;
    if (offset != candidate.state_size || offset > TZ_RESOURCE_MAX_STATE) return TZ_RES_FORMAT;
    if (candidate.retain) {
        bool selected = tz_u64(candidate.retain) != 0 || candidate.retain_size > TZ_RETAIN_DESCRIPTOR;
        bool identified = tz_u64(candidate.retain + 8) || tz_u64(candidate.retain + 16);
        if (selected != identified) return TZ_RES_FORMAT;
        if (!selected) candidate.retain = NULL;
    }
    unsigned first = candidate.offsets[image[5] >= 9 ? INT16_SLOT : REAL_SLOT];
    candidate.initial_offset = (uint8_t)first;
    unsigned initial = offset - first;
    if (candidate.code_size < initial) return TZ_RES_FORMAT;
    const uint8_t *floats = candidate.code + (candidate.offsets[REAL_SLOT] - first);
    for (unsigned i = 0; i < 4u * candidate.slot_counts[REAL_SLOT]; i += 4)
        if (!finite_real(tz_u32(floats + i))) return TZ_RES_FORMAT;
    candidate.code += initial;
    candidate.code_size -= initial;
    if (candidate.inputs > di_count || candidate.outputs > do_count ||
        candidate.state_size > capacity) return TZ_RES_CAPACITY;
    if (!valid_code(&candidate, image[5])) return TZ_RES_CODE;
    *vm = candidate;
    tz_resource_reset(vm);
    return TZ_RES_OK;
}

void tz_resource_reset(TzResource *vm)
{
    memset(vm->state, 0, vm->state_size);
    vm->state[M] = vm->initial_memory;
    unsigned first = vm->initial_offset;
    unsigned initial = vm->state_size - first;
    if (initial) memcpy(vm->state + first, vm->code - initial, initial);
    vm->fault = TZ_VM_OK;
    vm->fault_pc = 0;
    vm->fault_index = 0;
    vm->fault_count = 0;
}

/* Records are independent of RAM padding, timer counts and temporary slots.
 * Only the selected bytes leave the VM. The caller owns durable storage. */
static size_t record_size(const TzResource *vm)
{
    if (!vm || !vm->retain) return 0;
    size_t n = 4 + vm->retain_size + 4 + (vm->retain[0] != 0);
    for (unsigned bank = 0; bank < TZ_RESOURCE_BANKS; ++bank)
        for (unsigned bits = retain_mask(vm, bank); bits; bits &= bits - 1)
            n += slot_width[bank];
    return n;
}

size_t tz_resource_checkpoint(const TzResource *vm, uint8_t *record, size_t capacity)
{
    size_t n = record_size(vm);
    if (!n || !record || capacity < n || vm->fault) return 0;
    memcpy(record, vm->retain_size == TZ_RETAIN_EXTENDED ? "TZR2" : "TZR1", 4);
    memcpy(record + 4, vm->retain, vm->retain_size);
    uint8_t *p = record + 4 + vm->retain_size;
    if (vm->retain[0]) *p++ = vm->state[M] & vm->retain[0];
    for (unsigned bank = 0; bank < TZ_RESOURCE_BANKS; ++bank) {
        unsigned width = slot_width[bank];
        for (unsigned i = 0; i < 8 && i < vm->slot_counts[bank]; ++i) {
            if (!(retain_mask(vm, bank) & (1u << i))) continue;
            memcpy(p, vm->state + vm->offsets[bank] + width * i, width);
            p += width;
        }
    }
    tz_p32(p, tz_crc(record, n - 4));
    return n;
}

bool tz_resource_warm_start(TzResource *vm, const uint8_t *record, size_t size)
{
    if (!record || !size || size != record_size(vm) || memcmp(record, vm->retain_size == TZ_RETAIN_EXTENDED ? "TZR2" : "TZR1", 4) ||
        memcmp(record + 4, vm->retain, vm->retain_size) ||
        tz_u32(record + size - 4) != tz_crc(record, size - 4)) return false;
    const uint8_t *p = record + 4 + vm->retain_size;
    const uint8_t mask = vm->retain[0];
    if (mask && (*p & ~mask)) return false;
    const uint8_t *check = p + (mask != 0);
    for (unsigned bank = 0; bank <= REAL_SLOT; ++bank) {
        for (unsigned bits = retain_mask(vm, bank); bits; bits &= bits - 1) {
            if (bank == REAL_SLOT && !finite_real(tz_u32(check))) return false;
            check += slot_width[bank];
        }
    }
    tz_resource_reset(vm);
    if (mask) vm->state[M] = (vm->state[M] & ~mask) | *p++;
    for (unsigned bank = 0; bank < TZ_RESOURCE_BANKS; ++bank) {
        unsigned width = slot_width[bank];
        for (unsigned i = 0; i < 8 && i < vm->slot_counts[bank]; ++i) {
            if (!(retain_mask(vm, bank) & (1u << i))) continue;
            memcpy(vm->state + vm->offsets[bank] + width * i, p, width);
            p += width;
        }
    }
    return true;
}

static void set_bit(uint8_t *area, uint8_t mask, bool value)
{
    if (value) *area |= mask;
    else *area &= (uint8_t)~mask;
}

static unsigned bit_offset(const TzResource *vm, uint8_t arg)
{
    if (arg < 32) return arg < 16 ? Q : M;
    return vm->state_size - (vm->memory_bits - 1u) / 8 + (arg - 32u) / 8;
}

static bool read_bit(const TzResource *vm, uint8_t inputs, uint8_t arg)
{
    uint8_t area = arg < 8 ? inputs : vm->state[bit_offset(vm, arg)];
    return (area & (1u << (arg & 7))) != 0;
}

static bool rising(uint8_t *history, uint8_t id, bool in)
{
    uint8_t mask = (uint8_t)(1u << id);
    bool result = in && !(*history & mask);
    set_bit(history, mask, in);
    return result;
}

static bool timer(uint8_t op, uint8_t *s, uint8_t id, bool in, uint32_t now, uint32_t pt, uint8_t *et)
{
    uint8_t mask = (uint8_t)(1u << id);
    uint8_t *start = s + START + 4u * id;
    bool active = s[ACTIVE] & mask, done = s[DONE] & mask;
    bool was_active = active, was_done = done;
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
        /* TON_ET enters timing before comparing PT, like matiec. Keep
         * the classic TON instruction's immediate zero-preset behavior. */
        if ((was_active || !et) && now - tz_u32(start) >= pt) done = true;
    }
    if (et) {
        uint32_t elapsed = active ? now - tz_u32(start) : 0;
        if (op == TOF && !in && !active) elapsed = was_active ? pt : tz_u32(et);
        /* A changed PT only affects a timer still timing. A completed
         * timer retains the ET it had at expiry until it is rearmed. */
        if (op != TOF && done) elapsed = was_done ? tz_u32(et) : pt;
        tz_p32(et, elapsed);
    }
    set_bit(s + ACTIVE, mask, active);
    set_bit(s + DONE, mask, done);
    if (op == TOF) return in || active;
    return op == TP ? active : done;
}

static int64_t read_number(const TzResource *vm, uint8_t arg, const uint8_t **cursor)
{
    unsigned bank = operand_bank(arg);
    unsigned width = slot_width[slot_type(bank)];
    const uint8_t *src;
    if (arg & LITERAL) {
        src = *cursor;
        *cursor += width;
    } else {
        unsigned base = bank == CV_BANK ? START + 4u * vm->timers + 2 : vm->offsets[slot_type(bank)];
        unsigned index = wide_slot(arg) ? *(*cursor)++ : arg & 7;
        src = vm->state + base + index * width;
    }
    if (width == 1) return slot_type(bank) == SINT_SLOT && *src >= 128 ? (int)*src - 256 : *src;
    int64_t value = width == 2 ? tz_u16(src) : tz_u32(src);
    if (unsigned_type(slot_type(bank))) return value;
    if (value > (width == 2 ? INT16_MAX : INT32_MAX)) value -= INT64_C(1) << (8 * width);
    return value;
}

/* Keep the accumulator as raw bits between instructions, including MUX and spills. */
static float as_real(int32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static bool store_real(TzResource *vm, int32_t *acc, float value)
{
    memcpy(acc, &value, sizeof value);
    if (finite_real((uint32_t)*acc)) return true;
    vm->fault = TZ_VM_OVERFLOW;
    return false;
}

#ifndef TZ_RESOURCE_NO_MATH
/* Use the same double precision intermediates as matiec's REAL functions. */
static bool real_math(uint8_t op, TzResource *vm, int32_t *acc)
{
    double x = as_real(*acc);
    switch (op) {
    case SQRT_REAL:
        if (x < 0.0) {
            vm->fault = TZ_VM_SQRT_DOMAIN;
            return false;
        }
        return store_real(vm, acc, (float)sqrt(x));
    case SIN_REAL: return store_real(vm, acc, (float)sin(x));
    case COS_REAL: return store_real(vm, acc, (float)cos(x));
    case EXP_REAL:
        /* Below -104 even the smallest binary32 subnormal rounds to zero.
         * Bound exp itself and check the result before narrowing to float. */
        if (x <= -104.0) return store_real(vm, acc, 0.0f);
        if (x < 89.0) {
            double result = exp(x);
            if (result <= FLT_MAX) return store_real(vm, acc, (float)result);
        }
        vm->fault = TZ_VM_OVERFLOW;
        return false;
    default: return false;
    }
}
#endif

static bool convert(uint8_t op, TzResource *vm, int32_t *acc)
{
    if (op == ABS_REAL) { *acc &= INT32_MAX; return true; }
    if (op == NEG_REAL) { *acc ^= INT32_MIN; return true; }
    if (op == INT_TO_REAL || op == DINT_TO_REAL) return store_real(vm, acc, (float)*acc);
    if (op == INT_TO_DINT) return true;
    int32_t result = *acc;
    if (op != DINT_TO_INT) {
        float value = as_real(*acc);
        /* Check before casting. INT32_MAX rounds up when represented as a float. */
        if (!(value >= -2147483648.0f && value < 2147483648.0f)) goto overflow;
        result = (int32_t)value;
        if (op == REAL_TO_INT || op == REAL_TO_DINT) {
            float fraction = value - (float)result;
            if (fraction > 0.5f || (fraction == 0.5f && result % 2)) ++result;
            if (fraction < -0.5f || (fraction == -0.5f && result % 2)) --result;
        }
    }
    if (op != REAL_TO_DINT && op != TRUNC_DINT &&
        (result < INT16_MIN || result > INT16_MAX)) goto overflow;
    *acc = result;
    return true;
overflow:
    vm->fault = TZ_VM_OVERFLOW;
    return false;
}

static bool real_operation(uint8_t op, TzResource *vm, const uint8_t **cursor,
                           int32_t *acc, int32_t rhs, bool select)
{
    if (op == LOAD || op == SELECT_VALUE) {
        if (op == LOAD || select) *acc = rhs;
        return true;
    }
    float a = as_real(*acc), b = as_real(rhs);
    switch (op) {
    case ADD: a += b; break;
    case SUB: a -= b; break;
    case MUL: a *= b; break;
    case DIV:
        if (b == 0.0f) { vm->fault = TZ_VM_DIV_ZERO; return false; }
        a /= b;
        break;
    case EQ: *acc = a == b; return true;
    case NE: *acc = a != b; return true;
    case LT: *acc = a < b; return true;
    case LE: *acc = a <= b; return true;
    case GT: *acc = a > b; return true;
    case GE: *acc = a >= b; return true;
    case MIN_VALUE: if (a > b) a = b; break;
    case MAX_VALUE: if (a < b) a = b; break;
    case LIMIT_VALUE: {
        uint8_t upper = *(*cursor)++;
        float mx = as_real((int32_t)read_number(vm, upper, cursor));
        a = a <= b ? b : (a < mx ? a : mx);
        break;
    }
    default: return false;
    }
    return store_real(vm, acc, a);
}

#if TZ_INSTRUCTION_VERSION >= 10
static bool shift_value(uint8_t op, TzResource *vm, int32_t *acc, int32_t count)
{
    static const uint8_t widths[] = {1, 8, 16, 32};
    unsigned width = widths[op & 3];
    if (count < 0) {
        vm->fault = TZ_VM_SHIFT_RANGE;
        vm->fault_index = count;
        vm->fault_count = (uint8_t)width;
        return false;
    }
    unsigned n = (unsigned)count;
    uint32_t value = (uint32_t)*acc;
    /* All widths are powers of two. Never shift a C operand by 32. */
    if (op >= ROTATE_LEFT) n &= width - 1;
    if (!n) return true;
    if (n >= width) value = 0;
    else if (op < SHIFT_RIGHT) value <<= n;
    else if (op < ROTATE_LEFT) value >>= n;
    else if (op < ROTATE_RIGHT) value = (value << n) | (value >> (width - n));
    else value = (value >> n) | (value << (width - n));
    value &= UINT32_MAX >> (32 - width);
    memcpy(acc, &value, sizeof value);
    return true;
}
#endif

/* Explicit sign extension, checked intermediates, no signed overflow. */
/* Keep the raw 32-bit accumulator representation between instructions.
 * Validate before narrowing, including when a conversion changes signedness. */
static int64_t integer_value(int32_t acc, unsigned type)
{
    return unsigned_type(type) ? (int64_t)(uint32_t)acc : acc;
}

static bool store_integer(TzResource *vm, int32_t *acc, unsigned type, int64_t value)
{
    const unsigned bits = 8u * slot_width[type];
    const int64_t span = INT64_C(1) << bits;
    const int64_t minimum = unsigned_type(type) ? 0 : -span / 2;
    if (value < minimum || value >= minimum + span) {
        vm->fault = TZ_VM_OVERFLOW;
        return false;
    }
    *acc = (int32_t)(value > INT32_MAX ? value - (INT64_C(1) << 32) : value);
    return true;
}

#if TZ_INSTRUCTION_VERSION >= 12
static bool cast_value(uint8_t op, uint8_t signature, TzResource *vm, int32_t *acc)
{
    unsigned from = signature >> 4, to = signature & 15;
    int64_t value = integer_value(*acc, from);
    if (to == REAL_SLOT) return store_real(vm, acc, (float)value);
    if (from == REAL_SLOT) {
        float input = as_real(*acc);
        if (!(input >= -2147483648.0f && input < 4294967296.0f)) {
            vm->fault = TZ_VM_OVERFLOW;
            return false;
        }
        value = (int64_t)input;
        if (op != TRUNC_EXT) {
            float fraction = input - (float)value;
            if (fraction > 0.5f || (fraction == 0.5f && value % 2)) ++value;
            if (fraction < -0.5f || (fraction == -0.5f && value % 2)) --value;
        }
    }
    return store_integer(vm, acc, to, value);
}
#endif

static bool numeric(uint8_t op, TzResource *vm, const uint8_t **cursor, int32_t *acc, uint8_t inputs)
{
#if TZ_INSTRUCTION_VERSION >= 12
    if (op == CAST_VALUE || op == TRUNC_EXT) return cast_value(op, *(*cursor)++, vm, acc);
    if (op == ABS_SINT) return store_integer(vm, acc, SINT_SLOT, *acc < 0 ? -*acc : *acc);
#endif
    if (op == ABS_INT || op == ABS_DINT) {
        if (*acc == (op == ABS_INT ? INT16_MIN : INT32_MIN)) {
            vm->fault = TZ_VM_OVERFLOW;
            return false;
        }
        if (*acc < 0) *acc = -*acc;
        return true;
    }
    if (op >= ABS_REAL && op <= NEG_REAL) return convert(op, vm, acc);
#ifndef TZ_RESOURCE_NO_MATH
    if (op >= SQRT_REAL && op <= EXP_REAL) return real_math(op, vm, acc);
#endif
    bool select = op == SELECT_VALUE && read_bit(vm, inputs, *(*cursor)++);
    uint8_t arg = *(*cursor)++;
    unsigned bank = operand_bank(arg);
    unsigned width = slot_width[slot_type(bank)];
    if (op == STORE) {
        unsigned index = wide_slot(arg) ? *(*cursor)++ : arg & 7;
        uint8_t *slot = vm->state + vm->offsets[slot_type(bank)] + index * width;
        if (width == 1) *slot = (uint8_t)*acc;
        else if (width == 2) tz_p16(slot, (uint16_t)*acc);
        else tz_p32(slot, (uint32_t)*acc);
        return true;
    }
    int64_t b = read_number(vm, arg, cursor);
#if TZ_INSTRUCTION_VERSION >= 10
    if (is_shift(op)) return shift_value(op, vm, acc, (int32_t)b);
#endif
    if (bank == REAL_BANK) return real_operation(op, vm, cursor, acc, (int32_t)b, select);
    unsigned type = slot_type(bank);
    int64_t a = integer_value(*acc, type);
    switch (op) {
    case LOAD: a = b; break;
    case BIT_AND: a &= b; break;
    case BIT_OR: a |= b; break;
    case BIT_XOR: a ^= b; break;
    case ADD: a += b; break;
    case SUB: a -= b; break;
    case MUL:
        /* A full UDINT product need not fit a signed 64-bit intermediate. */
        if (type == UDINT_SLOT && (uint64_t)a * (uint64_t)b > UINT32_MAX) {
            vm->fault = TZ_VM_OVERFLOW;
            return false;
        }
        a *= b;
        break;
    /* matiec returns zero for MOD by zero. Both operands are widened
     * before taking the remainder, including DINT_MIN MOD -1. */
    case MOD_VALUE: a = b ? a % b : 0; break;
    case DIV: if (!b) { vm->fault = TZ_VM_DIV_ZERO; return false; } a /= b; break;
    case EQ: a = a == b; break;
    case NE: a = a != b; break;
    case LT: a = a < b; break;
    case LE: a = a <= b; break;
    case GT: a = a > b; break;
    case GE: a = a >= b; break;
    case MIN_VALUE: if (a > b) a = b; break;
    case MAX_VALUE: if (a < b) a = b; break;
    case SELECT_VALUE: if (select) a = b; break;
    case LIMIT_VALUE: {
        uint8_t upper = *(*cursor)++;
        int64_t mx = read_number(vm, upper, cursor);
        a = a <= b ? b : (a < mx ? a : mx);
        break;
    }
    default: return false;
    }
    return store_integer(vm, acc, type, a);
}

bool tz_resource_scan(TzResource *vm, uint32_t logical_ms, uint8_t inputs, uint8_t *outputs)
{
    if (!vm || !vm->code || !outputs || vm->fault) return false;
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
        if (op == MUX_BIT || op == MUX_VALUE) {
            uint8_t count = *p++;
            if (acc < 0 || acc >= count) {
                vm->fault = TZ_VM_MUX_RANGE;
                vm->fault_pc = (uint16_t)(p - vm->code - 2);
                vm->fault_index = acc;
                vm->fault_count = count;
                return false;
            }
            if (op == MUX_BIT) {
                uint8_t bit = p[acc];
                acc = (bit == 24 || bit == 25) ? bit == 25 : read_bit(vm, inputs, bit);
                p += count;
            } else {
                unsigned choice = (unsigned)acc;
                for (unsigned i = 0; i < count; ++i) {
                    uint8_t arg = *p++;
                    int32_t value = (int32_t)read_number(vm, arg, &p);
                    if (i == choice) acc = value;
                }
            }
            continue;
        }
        if (op >= LOAD) {
            const uint8_t *instruction = p - 1;
            if (!numeric(op, vm, &p, &acc, inputs)) {
                vm->fault_pc = (uint16_t)(instruction - vm->code);
                return false;
            }
            continue;
        }
        uint8_t arg = *p++;
        if (op == SELECT_BIT) {
            if (read_bit(vm, inputs, arg)) acc = read_bit(vm, inputs, *p);
            ++p;
        } else if ((op >= TON && op <= TP) || (op >= TON_ET && op <= TP_ET)) {
            uint32_t pt = tz_u32(p);
            p += 4;
            uint8_t *et = NULL;
            if (op >= TON_ET) {
                op -= TON_ET - TON;
                et = state + vm->offsets[TIME_SLOT] + 4u * *p++;
            }
            acc = timer(op, state, arg, acc, logical_ms, pt, et);
        } else if (op == R_TRIG || op == F_TRIG) {
            acc = rising(history, arg, op == R_TRIG ? acc : !acc);
        } else if (op == CTU || op == CTD || op == CTUD) {
            bool pulse = rising(history + 1, arg, acc);
            bool up = op != CTD && pulse, down = op == CTD && pulse;
            bool reset = false;
            if (op == CTUD) {
                down = rising(history, p[0], read_bit(vm, inputs, p[1]));
                reset = read_bit(vm, inputs, p[2]);
                p += 3;
            }
            uint8_t *cv = history + 2 + arg * 2;
            uint16_t value = tz_u16(cv), preset = tz_u16(p + 1);
            bool control = read_bit(vm, inputs, *p);
            if (reset || (op == CTU && control)) value = 0;
            else if (control) value = preset;
            else if (up && !down && value < preset) value++;
            else if (down && !up && value) value--;
            tz_p16(cv, value);
            acc = op == CTD ? value == 0 : value >= preset;
            p += 3;
        } else {
            bool bit = read_bit(vm, inputs, arg);
            switch (op) {
            case LD:   acc = bit; break;
            case LDN:  acc = !bit; break;
            case AND:  acc = acc && bit; break;
            case ANDN: acc = acc && !bit; break;
            case OR:   acc = acc || bit; break;
            case ORN:  acc = acc || !bit; break;
            case XOR:  acc = acc != bit; break;
            case ST:   set_bit(state + bit_offset(vm, arg), 1u << (arg & 7), acc); break;
            default: return false;
            }
        }
    }
    return false;
}
