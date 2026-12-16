#include "tizi_resource.h"
#include "tizi_wire.h"
#include <float.h>
#ifdef TZ_RESOURCE_NO_MATH
#define TZ_INSTRUCTION_VERSION 6
#else
#include <math.h>
#define TZ_INSTRUCTION_VERSION 18
_Static_assert(sizeof(double) == 8 && DBL_MANT_DIG == 53 && DBL_MAX_EXP == 1024, "UCODE LREAL requires binary64");
#endif

_Static_assert(sizeof(float) == 4 && FLT_RADIX == 2 && FLT_MANT_DIG == 24 && FLT_MAX_EXP == 128,
               "UCODE REAL requires binary32");

enum {
    LD = 1, LDN, AND, ANDN, OR, ORN, XOR, ST, NOT, TON, TOF, TP,
    R_TRIG, F_TRIG, CTU, CTD, IF, ELSE, END_IF,
    TON_ET, TOF_ET, TP_ET, CTUD, SELECT_BIT, MUX_BIT, LOOP, END_LOOP, BREAK_IF, CHECK_STEP, FIRMWARE_CALL,
    LOAD = 32, STORE, ADD, SUB, MUL, DIV, EQ, NE, LT, LE, GT, GE,
    MIN_VALUE, MAX_VALUE, ABS_INT, ABS_DINT, SELECT_VALUE, LIMIT_VALUE, MUX_VALUE,
    ABS_REAL, INT_TO_REAL, DINT_TO_REAL, REAL_TO_INT, REAL_TO_DINT, INT_TO_DINT, DINT_TO_INT,
    TRUNC_INT, TRUNC_DINT, NEG_REAL, SQRT_REAL, SIN_REAL, COS_REAL, EXP_REAL,
    BIT_AND, BIT_OR, BIT_XOR,
    /* Four contiguous variants per operation, ordered BOOL, BYTE, WORD, DWORD. */
    SHIFT_LEFT = 68, SHIFT_RIGHT = 72, ROTATE_LEFT = 76, ROTATE_RIGHT = 80,
    MOD_VALUE = 84, CAST_VALUE, TRUNC_EXT, ABS_SINT,
    ABS_LINT, ABS_LREAL, NEG_LREAL, SHL_LWORD, SHR_LWORD, ROL_LWORD, ROR_LWORD,
    SQRT_LREAL, SIN_LREAL, COS_LREAL, EXP_LREAL, TEXT_OP = 100, READ_RTC, AS_DINT, AS_TIME, TYPED_CALL, END = 255
};
enum { Q, M, ACTIVE, DONE, START, WIDE_CV = 107 };
enum { INT16_SLOT, INT32_SLOT, TIME_SLOT, REAL_SLOT, BYTE_SLOT, WORD_SLOT, DWORD_SLOT,
       SINT_SLOT, USINT_SLOT, UINT_SLOT, UDINT_SLOT, LINT_SLOT, ULINT_SLOT, LWORD_SLOT, LREAL_SLOT, BOOLEAN, EMPTY };
enum { CV_BANK = 3, REAL_BANK = 4, LITERAL = 128, DEPTH_LIMIT = 8 };

static const uint8_t slot_width[] = {2, 4, 4, 4, 1, 2, 4, 1, 1, 2, 4, 8, 8, 8, 8};
_Static_assert(sizeof slot_width == TZ_RESOURCE_BANKS, "slot width table");

static bool integer_type(unsigned type)
{
    return type <= INT32_SLOT || (type >= SINT_SLOT && type <= ULINT_SLOT);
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

static unsigned flag_bytes(unsigned n)
{
    return n ? (n + 7) / 8 : 1;
}

static unsigned timer_start(const TzResource *vm)
{
    return ACTIVE + 2 * flag_bytes(vm->timers);
}

static unsigned counter_start(const TzResource *vm)
{
    return vm->offsets[0] - 2u * vm->counters;
}

/* Group 0 is M. The remaining groups follow the numeric bank order. */
static uint8_t selected_mask(const TzResource *vm, unsigned group, unsigned octet)
{
    if (!vm->retain) return 0;
    if (group > TZ_RESOURCE_LEGACY_BANKS) {
        if (vm->mask_size != TZ_RETAIN_WIDE_MASKS) return 0;
        return vm->extra_masks[TZ_RETAIN_HIGH_MASKS + 32 * (group - 1 - LINT_SLOT) + octet];
    }
    if (octet) return vm->extra_masks ? vm->extra_masks[group * 31 + octet - 1] : 0;
    if (group <= SINT_SLOT) return vm->retain[group];
    return vm->retain_size == TZ_RETAIN_EXTENDED ? vm->retain[group + 16] : 0;
}

/* v13 uses previously unused operand codes 96..106 plus a slot index. */
static bool wide_slot(uint8_t arg)
{
    return (arg >= 96 && arg < 96 + TZ_RESOURCE_LEGACY_BANKS) || (arg >= 112 && arg <= 115);
}

static unsigned operand_bank(uint8_t arg)
{
    if (arg == WIDE_CV) return CV_BANK;
    if (arg >= 112 && arg <= 115) return LINT_SLOT + 1 + (arg - 112);
    if (!wide_slot(arg)) return (arg & 127u) >> 3;
    unsigned type = arg - 96u;
    return type + (type >= REAL_SLOT);
}

static bool finite_lreal(uint64_t bits)
{
    return ((bits >> 52) & 2047u) != 2047u;
}

/* Return the operand type and skip its literal payload, or EMPTY on error. */
static uint8_t number_type(const TzResource *vm, uint8_t version, uint8_t op, uint8_t arg,
                           const uint8_t **p, const uint8_t *end)
{
    unsigned bank = operand_bank(arg);
    if (arg == WIDE_CV) {
        if (version < 14 || op == STORE || *p == end || **p < 8 || **p >= vm->counters) return EMPTY;
        ++*p;
        return INT16_SLOT;
    }
    if (wide_slot(arg)) {
        unsigned type = slot_type(bank);
        if (version < 13 || *p == end || **p >= vm->slot_counts[type]) return EMPTY;
        if (type >= LINT_SLOT ? version < 15 : **p < 8) return EMPTY;
        ++*p;
        return (uint8_t)type;
    }
    if (bank == CV_BANK) {
        if (version < 3 || (arg & LITERAL) || op == STORE || (arg & 7) >= vm->counters)
            return EMPTY;
        return INT16_SLOT;
    }
    bank = slot_type(bank);
    if ((bank > UDINT_SLOT && (version < 15 || !(arg & LITERAL))) || (bank >= SINT_SLOT && version < 12) || (bank >= BYTE_SLOT && version < 8) ||
        (bank == REAL_SLOT && version < 6)) return EMPTY;
    if (arg & LITERAL) {
        unsigned width = slot_width[bank];
        if ((arg & 7) || op == STORE || (size_t)(end - *p) < width) return EMPTY;
        if (bank == REAL_SLOT && !finite_real(tz_u32(*p))) return EMPTY;
        if (bank == LREAL_SLOT && !finite_lreal(tz_u64(*p))) return EMPTY;
        *p += width;
    } else if ((arg & 7) >= vm->slot_counts[bank]) return EMPTY;
    return (uint8_t)bank;
}

#if TZ_INSTRUCTION_VERSION >= 17
/* Both transitions must stay stable for PT. Use the scan clock, including
 * skipped cycles, and unsigned subtraction across its 32-bit wrap. */
static bool di_filter(uint8_t *s, bool input, uint32_t pt, uint32_t now)
{
    if (s[0] != input) {
        s[0] = input;
        tz_p32(s + 2, now);
    }
    if ((uint32_t)(now - tz_u32(s + 2)) >= pt) s[1] = input;
    return s[1] != 0;
}

#define TZ_FIRMWARE_BLOCK(id, name, version, in, pt, out, size, impl) \
    {id, #name, version, TZ_FW_##in, TZ_FW_##pt, TZ_FW_##out, size, impl, 0, NULL, NULL},

static void fw_range(uint8_t *state, const uint64_t *inputs, uint64_t *outputs, uint32_t now)
{
    (void)state;
    (void)now;
    int32_t value = (int32_t)inputs[0], low = (int32_t)inputs[1], high = (int32_t)inputs[2];
    outputs[0] = (uint32_t)(low > high ? 0 : value < low ? low : value > high ? high : value);
    outputs[1] = low <= value && value <= high;
}
#define TZ_FIRMWARE_TYPED(id, name, version, in, out, revision, types, ins, outs, size, impl) \
    {id, #name, version, 128 | in, out, revision, size, NULL, types, impl, NULL},

static void fw_io_word(TzDeviceIO *io, uint8_t *state, const uint64_t *in, uint64_t *out, uint32_t now)
{
    (void)state;
    (void)now;
    if (!io || in[0] >= TZ_IO_WORDS || in[1] > UINT16_MAX) return;
    io->output[in[0]] = (uint16_t)in[1];
    out[0] = io->input[in[0]];
    out[1] = 1;
}

#define TZ_FIRMWARE_DEVICE(id, name, version, in, out, revision, types, ins, outs, size, impl) \
    {id, #name, version, 128 | in, out, revision, size, NULL, types, NULL, impl},
static const TzFirmwareBlock builtins[] = {
#include "tizi_firmware.def"
};
#undef TZ_FIRMWARE_DEVICE
#undef TZ_FIRMWARE_TYPED
#undef TZ_FIRMWARE_BLOCK
static const TzFirmwareRegistry defaults = {builtins, sizeof builtins / sizeof *builtins};

static const TzFirmwareBlock *binding(const TzFirmwareRegistry *registry, const uint8_t *d)
{
    if (!registry || !registry->blocks) return NULL;
    const TzFirmwareBlock *result = NULL;
    for (size_t i = 0; i < registry->count; ++i) {
        const TzFirmwareBlock *b = registry->blocks + i;
        if (b->id != tz_u16(d) || b->version != d[2]) continue;
        if ((d[3] & 128) ? ((!!b->typed == !!b->device) || !(d[3] & 127) || !d[4] || (d[3]&127)+d[4] > 16) : !b->call)
            return NULL;
        if (result || b->input_type != d[3] || b->preset_type != d[4] ||
            b->output_type != d[5] || b->state_bytes != d[6]) return NULL;
        result = b;
    }
    return result;
}
#else
static const TzFirmwareRegistry defaults = {NULL, 0};
#endif

const TzFirmwareRegistry *tz_firmware_default(void)
{
    return &defaults;
}

/* Validate all paths in a single pass. Each skip must land immediately
 * after its paired delimiter. Neither arm may inherit a stale accumulator. */
#if TZ_INSTRUCTION_VERSION >= 18
/* v18 text descriptors are (capacity, USINT length slot, UDINT data slots).
 * Payload words are big-endian in logical character order, little-endian in RAM.
 * Validate and execute through the same bounded decoder. */
static uint8_t text_byte(const uint8_t *words, const uint8_t *desc, unsigned index)
{
    return words[4u * desc[2 + index / 4] + 3 - index % 4];
}

static bool text_operation(const TzResource *vm, const uint8_t **cursor, const uint8_t *end, bool execute)
{
    enum { LEFT, RIGHT, MID, DELETE_TEXT, INSERT, REPLACE, FIND, CONCAT };
    const uint8_t *p = *cursor;
    if (end - p < 2) return false;
    unsigned op = *p++, width = *p++;
    if (width < 1 || width > 2 || op > CONCAT) return false;
    unsigned inputs = op < INSERT ? 1 : 2;
    unsigned indices = op >= FIND ? 0 : (op == LEFT || op == RIGHT || op == INSERT) ? 1 : 2;
    const uint8_t *desc[3] = {0};
    unsigned args[2] = {0}, sizes[2] = {0};
    uint8_t *words = vm->state + vm->offsets[UDINT_SLOT];
    uint8_t *lengths = vm->state + vm->offsets[USINT_SLOT];
    uint8_t *integers = vm->state + vm->offsets[INT16_SLOT];
    for (unsigned i = 0; i <= inputs; ++i) {
        if (i == inputs) {
            for (unsigned j = 0; j < indices; ++j) {
                if (p == end || *p >= vm->slot_counts[INT16_SLOT]) return false;
                if (execute) {
                    int16_t value = (int16_t)tz_u16(integers + 2u * *p);
                    args[j] = value < 0 ? 0 : (unsigned)value;
                }
                ++p;
            }
            if (op == FIND) {
                if (p == end || *p >= vm->slot_counts[INT16_SLOT]) return false;
                desc[i] = p++;
                break;
            }
        }
        if (end - p < 2 || p[1] >= vm->slot_counts[USINT_SLOT]) return false;
        desc[i] = p;
        unsigned count = (p[0]*width+3)/4;
        p += 2;
        if ((size_t)(end - p) < count) return false;
        for (unsigned j = 0; j < count; ++j)
            if (*p++ >= vm->slot_counts[UDINT_SLOT]) return false;
    }
    *cursor = p;
    if (!execute) return true;
    for (unsigned i = 0; i < inputs; ++i) {
        sizes[i] = lengths[desc[i][1]];
        if (sizes[i] > desc[i][0]) return false;
    }
    unsigned n = sizes[0], m = sizes[1], first = 0, take = args[0], pos = args[1];
    if (op == FIND) {
        unsigned answer = 0;
        for (unsigned i = 0; i+m <= n; ++i) {
            unsigned j = 0;
            while (j < m*width && text_byte(words, desc[0], i*width+j) == text_byte(words, desc[1], j)) ++j;
            if (j == m*width) { answer = i+1; break; }
        }
        tz_p16(integers + 2u * *desc[inputs], (uint16_t)answer);
        return true;
    }
    if (op == MID || op == DELETE_TEXT || op == REPLACE) first = pos ? pos-1 : 0;
    if (op == RIGHT) first = take > n ? 0 : n-take;
    if (op == INSERT || op == CONCAT) { first = op == INSERT ? args[0] : n; take = 0; }
    if (first > n) first = n;
    if (take > n-first) take = n-first;
    unsigned length = op <= MID ? take : n-take+m;
    const uint8_t *dest = desc[inputs];
    if (length > *dest) return false;
    /* Stage only the result so aliased inputs remain readable until commit.
     * A WSTRING holds at most 255 two-byte code units. */
    uint8_t result[510];
    for (unsigned j = 0; j < length*width; ++j) {
        if (op <= MID) result[j] = text_byte(words, desc[0], first*width+j);
        else if (j < first*width) result[j] = text_byte(words, desc[0], j);
        else if (j < (first+m)*width) result[j] = text_byte(words, desc[1], j-first*width);
        else result[j] = text_byte(words, desc[0], j+take*width-m*width);
    }
    lengths[dest[1]] = (uint8_t)length;
    for (unsigned j = 0; j < ((*dest*width+3)/4)*4; ++j)
        words[4u*dest[2+j/4]+3-j%4] = j < length*width ? result[j] : 0;
    return true;
}
#endif

static bool valid_code(const TzResource *vm, uint8_t version,
                       const uint16_t *points, unsigned count)
{
    uint16_t timers[TZ_RESOURCE_MAX_TIMERS] = {0}, counters[TZ_RESOURCE_MAX_COUNTERS] = {0};
    uint8_t edges[TZ_RESOURCE_MAX_EDGES] = {0}, type = EMPTY;
    uint8_t elapsed[32] = {0}, time_writes[32] = {0};
    for (unsigned i = 0; i < sizeof time_writes; ++i)
        time_writes[i] = selected_mask(vm, 1 + TIME_SLOT, i);
    uint16_t target[DEPTH_LIMIT];
    bool has_else[DEPTH_LIMIT];
#if TZ_INSTRUCTION_VERSION >= 16
    uint16_t loop_start[DEPTH_LIMIT] = {0}; /* nonzero only for loop frames */
#endif
    unsigned depth = 0;
    const uint8_t *p = vm->code, *end = p + vm->code_size;
    if (p == end || (*p != LD && *p != LDN && *p != LOAD && *p != LOOP && *p != READ_RTC && *p != TEXT_OP && *p != TYPED_CALL)) return false;
    while (p < end) {
        if (count && *points == p - vm->code) {
            ++points;
            --count;
        }
        uint8_t op = *p++;
        if (op == END) {
            if (count) return false;
            for (unsigned i = 0; i < sizeof elapsed; ++i)
                if (elapsed[i] & time_writes[i]) return false;
            return !depth && p == end;
        }
#if TZ_INSTRUCTION_VERSION >= 17
        if (op >= TEXT_OP && op <= AS_TIME) {
            if (version < 18) return false;
            if (op == TEXT_OP) {
                if (!text_operation(vm, &p, end, false)) return false;
                type = EMPTY;
            } else if (op == READ_RTC) type = LINT_SLOT;
            else {
                if (type != (op == AS_TIME ? INT32_SLOT : TIME_SLOT)) return false;
                type = op == AS_TIME ? TIME_SLOT : INT32_SLOT;
            }
            continue;
        }
        if (op == TYPED_CALL) {
            if (version < 18 || !vm->firmware || p == end || *p >= vm->firmware[0]) return false;
            const uint8_t *d = vm->firmware + 1 + *p++ * TZ_FW_DESCRIPTOR;
            if (!(d[3] & 128)) return false;
            unsigned n = (d[3]&127)+d[4];
            if ((size_t)(end-p) < 2*n) return false;
            const TzFirmwareBlock *block = binding(vm->registry, d);
            if (!block) return false;
            for (unsigned j = 0; j < n; ++j) {
                unsigned bank = *p++, slot = *p++;
                if (bank != ((block->pin_types >> (4*j)) & 15)) return false;
                if (slot >= (bank == BOOLEAN ? vm->memory_bits : vm->slot_counts[bank])) return false;
            }
            type = EMPTY;
            continue;
        }
        if (op == FIRMWARE_CALL) {
            if (version < 17 || !vm->firmware || end - p < 5 || *p >= vm->firmware[0] ||
                (vm->firmware[1 + *p * TZ_FW_DESCRIPTOR + 3] & 128) ||
                type != BOOLEAN || tz_u32(p + 1) > INT32_MAX) return false;
            p += 5;
            continue;
        }
#endif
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
        if (op >= ABS_LINT && op <= EXP_LREAL && (op < SHL_LWORD || op > ROR_LWORD)) {
            if (version < 15 || type != (op == ABS_LINT ? LINT_SLOT : LREAL_SLOT)) return false;
            continue;
        }
        if (is_shift(op) || (op >= SHL_LWORD && op <= ROR_LWORD)) {
            static const uint8_t types[] = {BOOLEAN, BYTE_SLOT, WORD_SLOT, DWORD_SLOT};
            if (version < 10 || p == end) return false;
            if (is_shift(op) ? type != types[op & 3] : (version < 15 || type != LWORD_SLOT)) return false;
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
            unsigned limit = version >= 15 ? LREAL_SLOT : UDINT_SLOT;
            bool float_pair = (from == LREAL_SLOT && to == REAL_SLOT) || (from == REAL_SLOT && to == LREAL_SLOT);
            if (type != from || from > limit || to > limit ||
                from == TIME_SLOT || to == TIME_SLOT ||
                (!integer_type(from) && !integer_type(to) && !float_pair)) return false;
            if (op == TRUNC_EXT && !((from == REAL_SLOT && to >= SINT_SLOT && to <= ULINT_SLOT) ||
                                     (from == LREAL_SLOT && integer_type(to)))) return false;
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
#if TZ_INSTRUCTION_VERSION >= 16
        if (op >= LOOP && op <= CHECK_STEP) {
            if (version < 16 || (op != CHECK_STEP && end - p < 2)) return false;
            if (op == LOOP) {
                if (depth == DEPTH_LIMIT) return false;
                loop_start[depth] = (uint16_t)(p + 2 - vm->code);
                target[depth++] = tz_u16(p);
            } else if (op == END_LOOP) {
                if (!depth || !loop_start[depth-1] || tz_u16(p) != loop_start[depth-1] ||
                    target[depth-1] != p + 2 - vm->code) return false;
                loop_start[--depth] = 0;
            } else {
                if (type != BOOLEAN) return false;
                if (op == BREAK_IF) {
                    unsigned i = depth;
                    while (i && !loop_start[i-1]) --i;
                    if (!i || tz_u16(p) != target[i-1]) return false;
                }
            }
            if (op != CHECK_STEP) p += 2;
            type = EMPTY;
            continue;
        }
#endif
        if (op == IF || op == ELSE || op == END_IF) {
            if (op == IF) {
                if (depth == DEPTH_LIMIT || type != BOOLEAN) return false;
                has_else[depth++] = false;
            } else {
                unsigned after = (unsigned)(p - vm->code) + (op == ELSE ? 2u : 0u);
                if (!depth || target[depth-1] != after) return false;
#if TZ_INSTRUCTION_VERSION >= 16
                if (loop_start[depth-1]) return false;
#endif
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
            bool bits = (bank >= BYTE_SLOT && bank <= DWORD_SLOT) || bank == LWORD_SLOT;
            if (bitwise && !bits) return false;
            if (bits && op >= ADD && op <= DIV) return false;
            if (op == LIMIT_VALUE) {
                if (p == end) return false;
                uint8_t upper = *p++;
                if (number_type(vm, version, op, upper, &p, end) != bank) return false;
            }
            if (bank == TIME_SLOT && op == STORE) {
                unsigned index = wide_slot(arg) ? p[-1] : arg & 7;
                time_writes[index / 8] |= (uint8_t)(1u << (index & 7));
            }
            if (bank == TIME_SLOT && (op == MUL || op == DIV)) return false;
            type = (op >= EQ && op <= GE) ? BOOLEAN : bank;
            continue;
        }
        if (op == LD || op == LDN) type = BOOLEAN;
        if (type != BOOLEAN) return false;
        if ((op >= TON && op <= TP) || (op >= TON_ET && op <= TP_ET)) {
            if (arg >= vm->timers || end - p < 4 || tz_u32(p) > INT32_MAX) return false;
            p += 4;
            uint16_t tag = (uint16_t)(op << 8);
            if (op >= TON_ET) {
                if (p == end || (version < 14 && *p >= 8) || *p >= vm->slot_counts[TIME_SLOT]) return false;
                uint8_t mask = (uint8_t)(1u << (*p & 7));
                if (!timers[arg] && (elapsed[*p / 8] & mask)) return false;
                elapsed[*p / 8] |= mask;
                tag |= *p++;
            }
            if (timers[arg] && (version < 5 || op < TON_ET || timers[arg] != tag)) return false;
            timers[arg] = tag;
        } else if (op == R_TRIG || op == F_TRIG) {
            /* In v3 only calls of the same trigger type can share history.
             * CTUD owns its CD bit exclusively, regardless of call order. */
            if (arg >= vm->edges || (edges[arg] && (version < 3 || edges[arg] != op))) return false;
            edges[arg] = op;
        } else if (op == CTU || op == CTD || op == CTUD) {
            if (arg >= vm->counters) return false;
            uint16_t tag = (uint16_t)(op << 8);
            if (op == CTUD) {
                if (end - p < 6 || p[0] >= vm->edges || !valid_bit(vm, p[1]) || !valid_bit(vm, p[2])) return false;
                if (!counters[arg] && edges[p[0]]) return false;
                edges[p[0]] = CTUD;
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

TzResourceResult tz_resource_load(TzResource *vm, const uint8_t *image, size_t size,
                                  uint8_t di_count, uint8_t do_count,
                                  uint8_t *state, size_t capacity)
{
    return tz_resource_load_bound(vm, image, size, di_count, do_count, state, capacity, &defaults, NULL);
}

TzResourceResult tz_resource_load_bound(TzResource *vm, const uint8_t *image, size_t size,
                                        uint8_t di_count, uint8_t do_count,
                                        uint8_t *state, size_t capacity,
                                        const TzFirmwareRegistry *registry, TzFirmwareError *missing)
{
    if (missing) *missing = (TzFirmwareError){0};
    if (!vm || !image || !state || size < TZ_RESOURCE_HEADER + 4 || size > TZ_RESOURCE_MAX_IMAGE ||
        memcmp(image, TZ_RESOURCE_MAGIC, 4) || tz_u32(image + 8) != size) return TZ_RES_FORMAT;
    if (tz_crc(image, size - 4) != tz_u32(image + size - 4)) return TZ_RES_CRC;
#if TZ_INSTRUCTION_VERSION >= 18
    const uint8_t *identity = NULL, *schedule = NULL;
    unsigned tasks = 0;
    if (image[4] == 2) {
        const uint8_t *cursor = image + 20, *end = image + size - 4;
        for (unsigned section = 1; section <= 3; ++section) {
            if (end - cursor < 6 || tz_u16(cursor) != section) return TZ_RES_FORMAT;
            uint32_t n = tz_u32(cursor + 2);
            cursor += 6;
            if (n > (size_t)(end - cursor)) return TZ_RES_FORMAT;
            if (section == 1) {
                if (n != 32) return TZ_RES_FORMAT;
                identity = cursor;
            } else if (section == 2) {
                if (n % 12 || n > TZ_TASK_MAX * 12) return TZ_RES_FORMAT;
                schedule = cursor;
                tasks = n / 12;
            } else {
                if (cursor + n != end || n < 24 || memcmp(cursor, TZ_RESOURCE_MAGIC, 4) || cursor[4] != 1 ||
                    tz_u32(cursor + 8) != n || memcmp(cursor + 5, image + 5, 3) ||
                    memcmp(cursor + 12, image + 12, 8)) return TZ_RES_FORMAT;
                if (tz_crc(cursor, n-4) != tz_u32(cursor+n-4)) return TZ_RES_CRC;
                image = cursor;
                size = n;
            }
            cursor += n;
        }
    }
#endif
    bool extended = image[5] >= 2 && image[5] <= TZ_INSTRUCTION_VERSION;
    if (image[4] != TZ_RESOURCE_FORMAT || (!extended && (image[5] != 1 || tz_u16(image + 18)))) return TZ_RES_VERSION;

    if (image[5] < 14 && (size > TZ_RESOURCE_LEGACY_IMAGE ||
                          tz_u16(image + 16) > TZ_RESOURCE_LEGACY_STATE)) return TZ_RES_FORMAT;
    TzResource candidate = {
        .edges = 8,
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
        if (candidate.code_size < TZ_RESOURCE_LEGACY_BANKS + 1) return TZ_RES_FORMAT;
        for (unsigned i = 0; i < TZ_RESOURCE_LEGACY_BANKS; ++i) {
            unsigned n = *candidate.code++;
            if ((image[5] < 14 && n > 64) || candidate.slot_counts[i] != (n > 8 ? 8 : n)) return TZ_RES_FORMAT;
            candidate.slot_counts[i] = (uint8_t)n;
        }
        candidate.memory_bits = *candidate.code++;
        if (candidate.memory_bits > (image[5] < 14 ? 128 : 232)) return TZ_RES_FORMAT;
        candidate.code_size -= TZ_RESOURCE_LEGACY_BANKS + 1;
    }
    if (image[5] >= 14) {
        if (candidate.code_size < 4) return TZ_RES_FORMAT;
        const uint8_t *counts = candidate.code;
        if ((image[5] < 18 && (counts[1] > 32 || counts[2] > 32)) ||
            counts[0] > TZ_RESOURCE_MAX_TIMERS || counts[1] > TZ_RESOURCE_MAX_COUNTERS ||
            counts[2] > TZ_RESOURCE_MAX_EDGES || counts[3] > (image[5] >= 15 ? 2 : 1) ||
            candidate.timers != (counts[0] > 8 ? 8 : counts[0]) ||
            candidate.counters != (counts[1] > 8 ? 8 : counts[1])) return TZ_RES_FORMAT;
        candidate.timers = counts[0];
        candidate.counters = counts[1];
        candidate.edges = counts[2];
        candidate.code += 4;
        candidate.code_size -= 4;
        if (counts[3]) {
            candidate.mask_size = counts[3] == 2 ? TZ_RETAIN_WIDE_MASKS : TZ_RETAIN_HIGH_MASKS;
            if (candidate.code_size < candidate.mask_size) return TZ_RES_FORMAT;
            candidate.extra_masks = candidate.code;
            candidate.retain_size = TZ_RETAIN_EXTENDED;
            candidate.code += candidate.mask_size;
            candidate.code_size -= candidate.mask_size;
        }
    } else if (candidate.timers > 8 || candidate.counters > 8) return TZ_RES_FORMAT;
    if (image[5] >= 15) {
        if (candidate.code_size < 4) return TZ_RES_FORMAT;
        memcpy(candidate.slot_counts + LINT_SLOT, candidate.code, 4);
        candidate.code += 4;
        candidate.code_size -= 4;
    }
    if (!candidate.period_ms || candidate.inputs > 8 || candidate.outputs > 8) return TZ_RES_FORMAT;
    unsigned offset = timer_start(&candidate) + 4u * candidate.timers;
#if TZ_INSTRUCTION_VERSION >= 17
    if (image[5] >= 17) {
        if (!candidate.code_size) return TZ_RES_FORMAT;
        unsigned count = candidate.code[0], bytes = 1 + count * TZ_FW_DESCRIPTOR;
        if ((!count && image[5] == 17) || count > TZ_FW_MAX || bytes > candidate.code_size) return TZ_RES_FORMAT;
        candidate.firmware = candidate.code;
        candidate.registry = registry;
        unsigned used = 0;
        for (unsigned i = 0; i < count; ++i) {
            const uint8_t *d = candidate.firmware + 1 + i * TZ_FW_DESCRIPTOR;
            if (tz_u16(d) < 0x8000 || !d[2] || d[7] != used) return TZ_RES_FORMAT;
            if (((d[3] & 128) ? image[5] < 18 : (d[3] != TZ_FW_BOOL || d[4] != TZ_FW_TIME || d[5] != TZ_FW_BOOL)) ||
                !binding(registry, d)) {
                if (missing) {
                    missing->id = tz_u16(d);
                    missing->version = d[2];
                    for (size_t j = 0; j < defaults.count; ++j)
                        if (defaults.blocks[j].id == missing->id) missing->name = defaults.blocks[j].name;
                }
                return TZ_RES_FIRMWARE;
            }
            used += d[6];
            if (used > UINT8_MAX) return TZ_RES_FORMAT;
        }
        candidate.code += bytes;
        candidate.code_size -= bytes;
        offset += used;
    }
#else
    (void)registry;
#endif
    if (extended) offset += flag_bytes(candidate.edges) + flag_bytes(candidate.counters) + 2u * candidate.counters;
    for (unsigned i = 0; i < TZ_RESOURCE_BANKS; ++i) {
        if (image[5] < 13 && candidate.slot_counts[i] > 8) return TZ_RES_FORMAT;
        candidate.offsets[i] = (uint16_t)offset;
        offset += candidate.slot_counts[i] * slot_width[i];
    }
    if (candidate.memory_bits > 8) offset += (candidate.memory_bits - 1u) / 8;
    if (offset != candidate.state_size || offset > TZ_RESOURCE_MAX_STATE) return TZ_RES_FORMAT;
    if (candidate.retain) {
        bool selected = false, high = false, wide = false;
        for (unsigned group = 0; group <= TZ_RESOURCE_BANKS; ++group) {
            unsigned n = group ? candidate.slot_counts[group-1] : candidate.memory_bits;
            if (!group && n < 8) n = 8;
            for (unsigned j = 0; j < (candidate.extra_masks ? 32u : 1u); ++j) {
                uint8_t mask = selected_mask(&candidate, group, j);
                if (!mask) continue;
                if (8*j >= n || (n-8*j < 8 && (mask >> (n-8*j)))) return TZ_RES_FORMAT;
                selected = true;
                if (j) high = true;
                if (group > TZ_RESOURCE_LEGACY_BANKS) wide = true;
            }
        }
        if (candidate.mask_size == TZ_RETAIN_WIDE_MASKS ? !wide : (candidate.extra_masks && !high)) return TZ_RES_FORMAT;
        bool identified = tz_u64(candidate.retain + 8) || tz_u64(candidate.retain + 16);
        if (selected != identified) return TZ_RES_FORMAT;
        if (!selected) candidate.retain = NULL;
    }
    unsigned first = candidate.offsets[image[5] >= 9 ? INT16_SLOT : REAL_SLOT];
    candidate.initial_offset = (uint16_t)first;
    unsigned initial = offset - first;
    if (candidate.code_size < initial) return TZ_RES_FORMAT;
    const uint8_t *floats = candidate.code + (candidate.offsets[REAL_SLOT] - first);
    for (unsigned i = 0; i < 4u * candidate.slot_counts[REAL_SLOT]; i += 4)
        if (!finite_real(tz_u32(floats + i))) return TZ_RES_FORMAT;
    if (candidate.slot_counts[LREAL_SLOT]) {
        const uint8_t *doubles = candidate.code + (candidate.offsets[LREAL_SLOT] - first);
        for (unsigned i = 0; i < 8u * candidate.slot_counts[LREAL_SLOT]; i += 8)
            if (!finite_lreal(tz_u64(doubles + i))) return TZ_RES_FORMAT;
    }
    candidate.code += initial;
    candidate.code_size -= initial;
    if (candidate.inputs > di_count || candidate.outputs > do_count ||
        candidate.state_size > capacity) return TZ_RES_CAPACITY;
    if (!valid_code(&candidate, image[5], NULL, 0)) return TZ_RES_CODE;
#if TZ_INSTRUCTION_VERSION >= 18
    unsigned previous = 0;
    for (unsigned i = 0; i < tasks; ++i) {
        const uint8_t *row = schedule + 12*i;
        uint16_t bounds[] = {tz_u16(row), tz_u16(row + 2)};
        if (bounds[0] < previous || bounds[1] <= bounds[0] || !tz_u32(row + 4) ||
            !valid_code(&candidate, image[5], bounds, 2)) return TZ_RES_FORMAT;
        previous = bounds[1];
    }
    candidate.build_id = identity;
    candidate.task_table = schedule;
    candidate.task_count = (uint8_t)tasks;
#endif
    *vm = candidate;
    tz_resource_reset(vm);
    return TZ_RES_OK;
}

void tz_resource_reset(TzResource *vm)
{
    if (vm->profile) memset(vm->profile, 0, sizeof *vm->profile);
    tz_resource_clear_forces(vm);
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
static unsigned descriptor_size(const TzResource *vm)
{
    return vm->retain_size + vm->mask_size;
}

static const char *record_magic(const TzResource *vm)
{
    if (vm->mask_size == TZ_RETAIN_WIDE_MASKS) return "TZR4";
    return vm->extra_masks ? "TZR3" : vm->retain_size == TZ_RETAIN_EXTENDED ? "TZR2" : "TZR1";
}

static unsigned memory_offset(const TzResource *vm, unsigned octet)
{
    return octet ? vm->state_size - flag_bytes(vm->memory_bits) + octet : M;
}

/* Iterate selected bytes in the same order for sizing, checkpoint, validation
 * and restore. A failed validation must not touch live RAM. */
enum RecordAction { MEASURE, SAVE, CHECK, RESTORE };
static size_t transfer(const TzResource *vm, enum RecordAction action, uint8_t *out, const uint8_t *in)
{
    size_t used = 8 + descriptor_size(vm);
    for (unsigned group = 0; group <= TZ_RESOURCE_BANKS; ++group) {
        unsigned count = group ? vm->slot_counts[group-1] : vm->memory_bits;
        for (unsigned j = 0; j < (vm->extra_masks ? flag_bytes(count) : 1u); ++j) {
            uint8_t bits = selected_mask(vm, group, j);
            if (!bits) continue;
            if (!group) {
                uint8_t *state = vm->state + memory_offset(vm, j);
                if (action == SAVE) *out++ = *state & bits;
                if (action == CHECK && (*in++ & ~bits)) return 0;
                if (action == RESTORE) *state = (*state & ~bits) | *in++;
                ++used;
                continue;
            }
            unsigned bank = group - 1, width = slot_width[bank];
            for (unsigned i = 8*j; bits; ++i, bits >>= 1) {
                if (!(bits & 1)) continue;
                uint8_t *state = vm->state + vm->offsets[bank] + i * width;
                if (action == SAVE) {
                    memcpy(out, state, width);
                    out += width;
                } else if (action != MEASURE) {
                    if (action == CHECK && bank == LREAL_SLOT && !finite_lreal(tz_u64(in))) return 0;
                    if (action == CHECK && bank == REAL_SLOT && !finite_real(tz_u32(in))) return 0;
                    if (action == RESTORE) memcpy(state, in, width);
                    in += width;
                }
                used += width;
            }
        }
    }
    return used;
}

size_t tz_resource_checkpoint(const TzResource *vm, uint8_t *record, size_t capacity)
{
    if (!vm || !vm->retain || !record) return 0;
    size_t n = transfer(vm, MEASURE, NULL, NULL);
    if (capacity < n || vm->fault) return 0;
    memcpy(record, record_magic(vm), 4);
    memcpy(record + 4, vm->retain, vm->retain_size);
    if (vm->extra_masks) memcpy(record + 4 + vm->retain_size, vm->extra_masks, vm->mask_size);
    transfer(vm, SAVE, record + 4 + descriptor_size(vm), NULL);
    tz_p32(record + n - 4, tz_crc(record, n - 4));
    return n;
}

bool tz_resource_warm_start(TzResource *vm, const uint8_t *record, size_t size)
{
    if (!vm || !vm->retain || !record || size != transfer(vm, MEASURE, NULL, NULL) ||
        memcmp(record, record_magic(vm), 4) || memcmp(record + 4, vm->retain, vm->retain_size) ||
        (vm->extra_masks && memcmp(record + 4 + vm->retain_size, vm->extra_masks, vm->mask_size)) ||
        tz_u32(record + size - 4) != tz_crc(record, size - 4)) return false;
    const uint8_t *data = record + 4 + descriptor_size(vm);
    if (!transfer(vm, CHECK, NULL, data)) return false;
    tz_resource_reset(vm);
    transfer(vm, RESTORE, NULL, data);
    return true;
}

bool tz_resource_restart(TzResource *vm, TzExecution *execution, TzStartMode mode,
                         const uint8_t *record, size_t size)
{
    if (!vm || !vm->code) return false;
    if (mode == TZ_COLD_START) tz_resource_reset(vm);
    else if (mode == TZ_WARM_START) {
        if (!tz_resource_warm_start(vm, record, size)) return false;
    } else if (mode == TZ_HOT_START) {
        if (vm->fault) return false; /* A fault requires an initialized state. */
        tz_resource_clear_forces(vm);
        vm->state[Q] = 0;
    } else return false;
    if (execution) memset(execution, 0, sizeof *execution);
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

void tz_resource_clear_forces(TzResource *vm)
{
    if (vm->forces) vm->forces->count = 0;
}

static const uint8_t *effective(const TzResource *vm, unsigned bank, unsigned index, const uint8_t *raw)
{
    if (vm->forces) {
        for (unsigned i = 0; i < vm->forces->count; ++i) {
            const TzOverride *e = vm->forces->entries + i;
            if (e->bank == bank && e->index == index) return e->value;
        }
    }
    return raw;
}

static unsigned edit_offset(const TzResource *vm, unsigned bank, unsigned index)
{
    if (bank == TZ_EDIT_Q) return Q;
    if (bank == TZ_EDIT_M) return memory_offset(vm, index / 8);
    return vm->offsets[bank] + index * slot_width[bank];
}

static bool valid_slot(const TzResource *vm, unsigned bank, unsigned index,
                       const uint8_t *v, size_t size, bool release)
{
    if (bank > TZ_EDIT_Q) return false;
    unsigned count = bank == TZ_EDIT_I ? vm->inputs : bank == TZ_EDIT_Q ? vm->outputs :
                     bank == TZ_EDIT_M ? (vm->memory_bits ? vm->memory_bits : 8) : vm->slot_counts[bank];
    unsigned width = bank >= TZ_EDIT_M ? 1 : slot_width[bank];
    if (index >= count || size != (release ? 0 : width)) return false;
    return release || !((bank >= TZ_EDIT_M && *v > 1) ||
        (bank == REAL_SLOT && !finite_real(tz_u32(v))) ||
        (bank == LREAL_SLOT && !finite_lreal(tz_u64(v))));
}

static bool valid_rows(const TzResource *vm, const uint8_t *rows, size_t count)
{
    uint8_t seen[16][32] = {{0}};
    for (size_t i = 0; i < count; ++i, rows += 18) {
        unsigned bank = rows[16], index = rows[17];
        if (bank > TZ_EDIT_M || !valid_slot(vm, bank, index, NULL, 0, true) ||
            (i && memcmp(rows - 18, rows, 16) >= 0)) return false;
        uint8_t mask = (uint8_t)(1u << (index % 8));
        if (seen[bank][index / 8] & mask) return false;
        seen[bank][index / 8] |= mask;
    }
    return true;
}

bool tz_migrate_slots(TzResource *dest, const uint8_t *rows, size_t count,
                      const TzResource *src, const uint8_t *old, size_t previous, uint16_t *copied)
{
    *copied = 0;
    if (!valid_rows(dest, rows, count) || (src && !valid_rows(src, old, previous))) return false;
    if (!src) return true;
    while (count && previous) {
        int cmp = memcmp(rows, old, 16);
        if (!cmp) {
            unsigned bank = rows[16], a = rows[17], b = old[17];
            if (bank != old[16]) return false;
            uint8_t *to = dest->state + edit_offset(dest, bank, a);
            const uint8_t *from = src->state + edit_offset(src, bank, b);
            if (bank == TZ_EDIT_M) set_bit(to, 1u << (a % 8), (*from >> (b % 8)) & 1);
            else memcpy(to, from, slot_width[bank]);
            ++*copied;
        }
        if (cmp <= 0) { rows += 18; --count; }
        if (cmp >= 0) { old += 18; --previous; }
    }
    return true;
}

bool tz_resource_edit(TzResource *vm, const uint8_t *request, size_t size,
                      uint8_t reply[2 * TZ_FORCE_MAX], uint16_t *length)
{
    if (!vm || !vm->forces || vm->fault || !request || !reply || !length || size < 3) return false;
    unsigned op = request[0], bank = request[1], index = request[2];
    const uint8_t *v = request + 3;
    if (op < TZ_WRITE_ONCE || op > TZ_RELEASE ||
        !valid_slot(vm, bank, index, v, size - 3, op == TZ_RELEASE)) return false;
    unsigned width = (unsigned)size - 3;

    TzForces *f = vm->forces;
    unsigned k = 0;
    while (k < f->count && (f->entries[k].bank != bank || f->entries[k].index != index)) ++k;
    if (op == TZ_WRITE_ONCE) {
        if (bank == TZ_EDIT_I || k != f->count) return false;
        uint8_t *target = vm->state + edit_offset(vm, bank, index);
        if (bank >= TZ_EDIT_M) set_bit(target, 1u << (index & 7), *v);
        else memcpy(target, v, width);
    } else if (op == TZ_FORCE) {
        if (k == TZ_FORCE_MAX) return false;
        if (k == f->count) ++f->count;
        TzOverride *entry = f->entries + k;
        entry->bank = (uint8_t)bank;
        entry->index = (uint8_t)index;
        memcpy(entry->value, v, width);
    } else if (k < f->count) {
        f->entries[k] = f->entries[--f->count];
    }
    for (unsigned i = 0; i < f->count; ++i) {
        reply[2*i] = f->entries[i].bank;
        reply[2*i+1] = f->entries[i].index;
    }
    *length = (uint16_t)(2*f->count);
    return true;
}

uint8_t tz_resource_debug_bits(const TzResource *vm, unsigned bank, uint8_t bits)
{
    if (vm->forces) {
        for (unsigned i = 0; i < vm->forces->count; ++i) {
            const TzOverride *e = vm->forces->entries + i;
            if (e->bank == bank && e->index < 8) set_bit(&bits, 1u << e->index, e->value[0]);
        }
    }
    return bits;
}

void tz_resource_debug_state(const TzResource *vm, unsigned offset, uint8_t *dst, unsigned size)
{
    if (offset > vm->state_size || size > vm->state_size - offset) return;
    memcpy(dst, vm->state + offset, size);
    if (!vm->forces) return;
    for (unsigned i = 0; i < vm->forces->count; ++i) {
        const TzOverride *e = vm->forces->entries + i;
        if (e->bank == TZ_EDIT_I) continue;
        unsigned start = edit_offset(vm, e->bank, e->index);
        if (e->bank >= TZ_EDIT_M) {
            if (start >= offset && start < offset + size)
                set_bit(dst + (start-offset), 1u << (e->index & 7), e->value[0]);
        } else {
            /* A numeric slot can straddle two snapshot pages. */
            for (unsigned j = 0; j < slot_width[e->bank]; ++j)
                if (start+j >= offset && start+j < offset+size) dst[start+j-offset] = e->value[j];
        }
    }
}

static bool read_bit(const TzResource *vm, uint8_t inputs, uint8_t arg)
{
    if (vm->forces && vm->forces->count) {
        unsigned bank = arg < 8 ? TZ_EDIT_I : arg < 16 ? TZ_EDIT_Q : TZ_EDIT_M;
        unsigned index = arg < 16 ? arg & 7 : arg < 24 ? arg - 16 : arg - 24;
        const uint8_t *v = effective(vm, bank, index, NULL);
        if (v) return *v;
    }
    uint8_t area = arg < 8 ? inputs : vm->state[bit_offset(vm, arg)];
    return (area & (1u << (arg & 7))) != 0;
}

static bool rising(uint8_t *history, uint8_t id, bool in)
{
    history += id / 8;
    uint8_t mask = (uint8_t)(1u << (id & 7));
    bool result = in && !(*history & mask);
    set_bit(history, mask, in);
    return result;
}

static bool timer(uint8_t op, TzResource *vm, uint8_t id, bool in, uint32_t now, uint32_t pt, uint8_t *et)
{
    uint8_t mask = (uint8_t)(1u << (id & 7));
    uint8_t *s = vm->state + 2 * (id / 8);
    uint8_t *start = vm->state + timer_start(vm) + 4u * id;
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
        unsigned base = bank == CV_BANK ? counter_start(vm) : vm->offsets[slot_type(bank)];
        unsigned index = (wide_slot(arg) || arg == WIDE_CV) ? *(*cursor)++ : arg & 7;
        src = vm->state + base + index * width;
        if (bank != CV_BANK) src = effective(vm, slot_type(bank), index, src);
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
        unsigned index = (wide_slot(arg) || arg == WIDE_CV) ? *(*cursor)++ : arg & 7;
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

#if TZ_INSTRUCTION_VERSION >= 15
#include "resource_wide.h"
#endif

bool tz_resource_scan(TzResource *vm, uint32_t logical_ms, uint8_t inputs, uint8_t *outputs)
{
    return tz_resource_scan_limited(vm, logical_ms, inputs, outputs, NULL);
}

#ifdef TZ_EXECUTION_DEBUG
static bool condition_matches(const TzResource *vm, const TzPredicate *predicate, uint8_t inputs);

static bool at_point(const uint16_t *points, unsigned count, uint16_t pc)
{
    for (unsigned i = 0; i < count && points[i] <= pc; ++i)
        if (points[i] == pc) return true;
    return false;
}
#endif

#if TZ_INSTRUCTION_VERSION >= 18
static void sample_timing(TzTiming *stats, uint64_t elapsed, uint32_t period)
{
    if (!stats->count || elapsed < stats->min_us) stats->min_us = elapsed;
    if (elapsed > stats->max_us) stats->max_us = elapsed;
    stats->last_us = elapsed;
    stats->jitter_us = stats->max_us - stats->min_us;
    stats->total_us += elapsed;
    ++stats->count;
    if (elapsed > (uint64_t)period * 1000) ++stats->overruns;
}

/* PC ranges are ordered and disjoint. A skipped task never enters the profile.
 * Elapsed time is scan CPU time across resume boundaries, excluding debug waits. */
static bool task_boundary(TzResource *vm, uint16_t pc, uint64_t elapsed)
{
    TzProfile *profile = vm->profile;
    if (profile->active >= 0) {
        unsigned index = (unsigned)profile->active;
        const uint8_t *row = vm->task_table + 12u*index;
        uint64_t duration = elapsed - profile->entered_us;
        unsigned watchdog = tz_u32(row+8);
        bool timeout = watchdog && duration >= (uint64_t)watchdog*1000;
        if (!timeout && pc < tz_u16(row+2)) return true;
        sample_timing(&profile->tasks[index], duration, tz_u32(row+4));
        profile->active = -1;
        if (timeout) {
            vm->fault = TZ_VM_WATCHDOG;
            vm->fault_pc = tz_u16(row);
            vm->fault_index = (int32_t)index;
            return false;
        }
    }
    while (profile->next < vm->task_count) {
        const uint8_t *row = vm->task_table + 12u*profile->next;
        if (pc < tz_u16(row)) break;
        unsigned index = profile->next++;
        if (pc < tz_u16(row+2)) {
            profile->entered_us = elapsed;
            profile->active = (int)index;
            break;
        }
    }
    return true;
}
#endif

static bool run_scan(TzResource *vm, uint32_t logical_ms, uint8_t inputs,
                     uint8_t *outputs, const TzScanLimits *limits, TzExecution *e)
{
    if (!vm || !vm->code || !outputs || vm->fault) return false;
    uint32_t remaining = limits && limits->instructions ? limits->instructions : TZ_SCAN_BUDGET;
    const bool timed = limits && (limits->timeout_us || (limits->now_us && vm->profile));
#if TZ_INSTRUCTION_VERSION >= 18
    if (vm->task_count && (!timed || !vm->profile)) {
        for (unsigned i = 0; i < vm->task_count; ++i)
            if (tz_u32(vm->task_table + 12*i + 8)) { vm->fault = TZ_VM_CLOCK; return false; }
    }
    if (vm->profile && (!e || !tz_execution_pending(e))) {
        vm->profile->active = -1;
        vm->profile->next = 0;
    }
#endif
    if (timed && !limits->now_us) return false;
    const uint64_t start = timed ? limits->now_us(limits->context) : 0;
    const uint8_t *p = vm->code, *end = p + vm->code_size;
    uint8_t *state = vm->state, *history = state + timer_start(vm) + 4u * vm->timers;
    int32_t acc = 0;
#if TZ_INSTRUCTION_VERSION >= 15 || defined(TZ_EXECUTION_DEBUG)
    uint64_t wide = 0;
#endif
    uint64_t spent = 0;
#ifdef TZ_EXECUTION_DEBUG
    bool first = true, resuming = e && tz_execution_pending(e);
    if (resuming) {
        p += e->pc;
        inputs = e->inputs;
        logical_ms = e->logical_ms;
        acc = e->acc;
        wide = e->wide;
        remaining = e->remaining;
        spent = e->elapsed_us;
    }
    if (e) e->reason = TZ_HALT_NONE;
#else
    (void)e;
#endif
    while (p < end) {
        /* Bound clock overhead on small targets. Always check before publishing Q. */
        bool check_time = !(remaining & 31u) || *p == END;
#ifdef TZ_EXECUTION_DEBUG
        uint8_t halt = TZ_HALT_NONE;
        if (e) {
            if (e->single && !first) halt = TZ_HALT_STEP;
            else if (!first || (!resuming && !e->single)) {
                uint16_t pc = (uint16_t)(p - vm->code);
                if (at_point(e->points, e->count, pc) ||
                    (at_point(e->conditional, e->conditional_count, pc) &&
                     condition_matches(vm, &e->before_instruction, inputs))) halt = TZ_HALT_BREAK;
            }
            first = false;
            check_time |= halt != TZ_HALT_NONE;
        }
#endif
#if TZ_INSTRUCTION_VERSION >= 18
        if (timed && vm->profile) {
            const TzProfile *profile = vm->profile;
            unsigned pc = (unsigned)(p - vm->code);
            if ((profile->active >= 0 && pc >= tz_u16(vm->task_table + 12*profile->active + 2)) ||
                (profile->next < vm->task_count && pc >= tz_u16(vm->task_table + 12*profile->next)))
                check_time = true;
        }
#endif
        uint64_t elapsed = timed && check_time ? spent + limits->now_us(limits->context) - start : 0;
#if TZ_INSTRUCTION_VERSION >= 18
        if (timed && check_time && vm->profile && !task_boundary(vm, (uint16_t)(p - vm->code), elapsed))
            return false;
#endif
        if (!remaining || (timed && limits->timeout_us && elapsed >= limits->timeout_us)) {
            vm->fault = remaining ? TZ_VM_TIMEOUT : TZ_VM_BUDGET;
            vm->fault_pc = (uint16_t)(p - vm->code);
            return false;
        }
#ifdef TZ_EXECUTION_DEBUG
        if (halt) {
            e->reason = halt;
            e->pc = (uint16_t)(p - vm->code);
            e->inputs = inputs;
            e->logical_ms = logical_ms;
            e->acc = acc;
            e->wide = wide;
            e->remaining = remaining;
            e->elapsed_us = elapsed;
            return true;
        }
#endif
        --remaining;
        uint8_t op = *p++;
#if TZ_INSTRUCTION_VERSION >= 17
        if (op == TEXT_OP) {
            const uint8_t *instruction = p - 1;
            if (!text_operation(vm, &p, end, true)) {
                vm->fault = TZ_VM_OVERFLOW;
                vm->fault_pc = (uint16_t)(instruction - vm->code);
                return false;
            }
            continue;
        }
        if (op == READ_RTC) {
            if (!vm->rtc_ms || !vm->rtc_ms(vm->rtc_context, &wide)) {
                vm->fault = TZ_VM_CLOCK;
                vm->fault_pc = (uint16_t)(p - vm->code - 1);
                return false;
            }
            continue;
        }
        if (op == AS_DINT || op == AS_TIME) continue;
        if (op == TYPED_CALL) {
            const uint8_t *d = vm->firmware + 1 + *p++ * TZ_FW_DESCRIPTOR;
            const TzFirmwareBlock *block = binding(vm->registry, d);
            uint8_t *private_state = history + flag_bytes(vm->edges) + flag_bytes(vm->counters) + d[7];
            uint64_t pins[16] = {0};
            unsigned in = d[3] & 127;
            for (unsigned j = 0; j < in; ++j) {
                unsigned bank = *p++, slot = *p++;
                if (bank == BOOLEAN) pins[j] = read_bit(vm, inputs, (uint8_t)(slot < 8 ? slot+16 : slot+24));
                else {
                    const uint8_t *data = effective(vm, bank, slot, state + edit_offset(vm, bank, slot));
                    for (unsigned k = 0; k < slot_width[bank]; ++k) pins[j] |= (uint64_t)data[k] << (8*k);
                }
            }
            if (block->device) block->device(vm->device_io, private_state, pins, pins+in, logical_ms);
            else block->typed(private_state, pins, pins+in, logical_ms);
            for (unsigned j = 0; j < d[4]; ++j) {
                unsigned bank = *p++, slot = *p++;
                uint8_t *data = state + edit_offset(vm, bank, slot);
                if (bank == BOOLEAN) set_bit(data, (uint8_t)(1u << (slot&7)), pins[in+j] != 0);
                else for (unsigned k = 0; k < slot_width[bank]; ++k) data[k] = (uint8_t)(pins[in+j] >> (8*k));
            }
            continue;
        }
        if (op == FIRMWARE_CALL) {
            const uint8_t *d = vm->firmware + 1 + *p++ * TZ_FW_DESCRIPTOR;
            const TzFirmwareBlock *block = binding(vm->registry, d);
            uint8_t *private_state = history + flag_bytes(vm->edges) + flag_bytes(vm->counters) + d[7];
            acc = block->call(private_state, acc != 0, tz_u32(p), logical_ms);
            p += 4;
            continue;
        }
#endif
#if TZ_INSTRUCTION_VERSION >= 16
        if (op >= LOOP && op <= CHECK_STEP) {
            if (op == CHECK_STEP) {
                if (!acc) {
                    vm->fault = TZ_VM_ZERO_STEP;
                    vm->fault_pc = (uint16_t)(p - vm->code - 1);
                    return false;
                }
            } else {
                p = op == END_LOOP || (op == BREAK_IF && acc) ? vm->code + tz_u16(p) : p + 2;
            }
            continue;
        }
#endif
        if (op == END) {
#if TZ_INSTRUCTION_VERSION >= 18
            if (timed && vm->profile) sample_timing(&vm->profile->scan, elapsed, vm->period_ms);
#endif
            *outputs = tz_resource_debug_bits(vm, TZ_EDIT_Q, state[Q]);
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
#if TZ_INSTRUCTION_VERSION >= 15
                    if (slot_type(operand_bank(arg)) >= LINT_SLOT) {
                        uint64_t value = read_wide(vm, arg, &p);
                        if (i == choice) wide = value;
                        continue;
                    }
#endif
                    int32_t value = (int32_t)read_number(vm, arg, &p);
                    if (i == choice) acc = value;
                }
            }
            continue;
        }
        if (op >= LOAD) {
            const uint8_t *instruction = p - 1;
#if TZ_INSTRUCTION_VERSION >= 15
            bool ok = wide_instruction(op, p) ? numeric_wide(op, vm, &p, &wide, &acc, inputs)
                                               : numeric(op, vm, &p, &acc, inputs);
#else
            bool ok = numeric(op, vm, &p, &acc, inputs);
#endif
            if (!ok) {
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
            acc = timer(op, vm, arg, acc, logical_ms, pt, et);
        } else if (op == R_TRIG || op == F_TRIG) {
            acc = rising(history, arg, op == R_TRIG ? acc : !acc);
        } else if (op == CTU || op == CTD || op == CTUD) {
            bool pulse = rising(history + flag_bytes(vm->edges), arg, acc);
            bool up = op != CTD && pulse, down = op == CTD && pulse;
            bool reset = false;
            if (op == CTUD) {
                down = rising(history, p[0], read_bit(vm, inputs, p[1]));
                reset = read_bit(vm, inputs, p[2]);
                p += 3;
            }
            uint8_t *cv = state + counter_start(vm) + arg * 2;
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

bool tz_resource_scan_limited(TzResource *vm, uint32_t logical_ms, uint8_t inputs,
                              uint8_t *outputs, const TzScanLimits *limits)
{
    return run_scan(vm, logical_ms, inputs, outputs, limits, NULL);
}

#ifdef TZ_EXECUTION_DEBUG
static bool decode_predicate(const TzResource *vm, TzPredicate *dest, const uint8_t *r, size_t size)
{
    if (size < 4 || r[0] > 5 || !valid_slot(vm, r[1], r[2], r+3, size-3, false)) return false;
    dest->comparison = r[0] + 1;
    dest->value.bank = r[1];
    dest->value.index = r[2];
    memcpy(dest->value.value, r+3, size-3);
    return true;
}

bool tz_execution_configure(const TzResource *vm, TzExecution *e,
                            const uint8_t *r, size_t size)
{
    if (!vm || !vm->code || vm->fault || !e || !r || !size) return false;
    unsigned action = *r++;
    --size;
    if (action == TZ_EXEC_POINTS || action == TZ_EXEC_WHEN) {
        const bool conditional = action == TZ_EXEC_WHEN;
        if (size > 2 * TZ_POINT_MAX + 12) return false;
        unsigned count = (unsigned)(size / 2);
        if (conditional && size) {
            count = *r++;
            --size;
            if (!count || count > TZ_POINT_MAX || size <= 2*count) return false;
        } else if ((size & 1) || count > TZ_POINT_MAX) return false;
        uint16_t points[TZ_POINT_MAX];
        for (unsigned i = 0; i < count; ++i) points[i] = tz_u16(r + 2*i);
        /* Decode the validated stream to reject duplicates, unsorted addresses
         * and addresses inside operands before replacing either group. */
        if (count && !valid_code(vm, TZ_INSTRUCTION_VERSION, points, count)) return false;
        if (conditional) {
            if (count && !decode_predicate(vm, &e->before_instruction, r + 2*count, size - 2*count))
                return false;
            // Convert existing unconditional points on this line atomically.
            unsigned keep = 0;
            for (unsigned i = 0; i < e->count; ++i)
                if (!at_point(points, count, e->points[i])) e->points[keep++] = e->points[i];
            e->count = (uint8_t)keep;
            memcpy(e->conditional, points, count * sizeof *points);
            e->conditional_count = (uint8_t)count;
        } else {
            memcpy(e->points, points, count * sizeof *points);
            e->count = (uint8_t)count;
        }
    } else if (action == TZ_EXEC_CONDITION) {
        if (size) return decode_predicate(vm, &e->after_scan, r, size);
        e->after_scan.comparison = 0;
    } else if (action == TZ_EXEC_STEP && !size) e->single = true;
    else return false;
    return true;
}

/* Order integer bit patterns by biasing the sign bit. For IEEE finite
 * values reverse negative magnitudes and normalize both encodings of zero. */
static uint64_t order_key(unsigned bank, const uint8_t *v)
{
    if (bank >= TZ_EDIT_M) return *v;
    unsigned width = slot_width[bank];
    uint64_t bits = width == 8 ? tz_u64(v) : width == 4 ? tz_u32(v) : width == 2 ? tz_u16(v) : *v;
    uint64_t sign = UINT64_C(1) << (8*width - 1);
    if (bank == REAL_SLOT || bank == LREAL_SLOT)
        return bits & sign ? sign - (bits ^ sign) : sign + bits;
    if (bank == SINT_SLOT || bank == INT16_SLOT || bank == INT32_SLOT ||
        bank == TIME_SLOT || bank == LINT_SLOT) return bits ^ sign;
    return bits;
}

static bool condition_matches(const TzResource *vm, const TzPredicate *predicate, uint8_t inputs)
{
    const TzOverride *c = &predicate->value;
    unsigned bank = c->bank, index = c->index;
    const uint8_t *raw = bank == TZ_EDIT_I ? &inputs : vm->state + edit_offset(vm, bank, index);
    uint8_t bit = (*raw >> (index & 7)) & 1;
    uint64_t a = order_key(bank, effective(vm, bank, index, bank >= TZ_EDIT_M ? &bit : raw));
    uint64_t b = order_key(bank, c->value);
    switch (predicate->comparison) {
    case 1: return a == b;
    case 2: return a != b;
    case 3: return a > b;
    case 4: return a >= b;
    case 5: return a < b;
    case 6: return a <= b;
    default: return false;
    }
}

bool tz_resource_execute(TzResource *vm, uint32_t logical_ms, uint8_t inputs,
                         uint8_t *outputs, const TzScanLimits *limits, TzExecution *e)
{
    if (!vm || !e || !vm->code || vm->fault || vm->state_size > sizeof e->working) return false;
    bool pending = tz_execution_pending(e);
    if (pending || e->single || e->count || e->conditional_count) {
        TzResource frame = *vm;
        frame.state = e->working;
        if (pending) inputs = e->inputs;
        else memcpy(frame.state, vm->state, vm->state_size);
        bool ok = run_scan(&frame, logical_ms, inputs, outputs, limits, e);
        e->single = false;
        if (!ok) {
            vm->fault = frame.fault;
            vm->fault_pc = frame.fault_pc;
            vm->fault_index = frame.fault_index;
            vm->fault_count = frame.fault_count;
            return false;
        }
        if (tz_execution_pending(e)) return true;
        memcpy(vm->state, frame.state, vm->state_size);
    } else if (!tz_resource_scan_limited(vm, logical_ms, inputs, outputs, limits)) return false;
    e->reason = e->after_scan.comparison && condition_matches(vm, &e->after_scan, inputs)
                ? TZ_HALT_CONDITION : TZ_HALT_NONE;
    e->pc = e->reason ? (uint16_t)(vm->code_size - 1) : 0;
    return true;
}
#endif
