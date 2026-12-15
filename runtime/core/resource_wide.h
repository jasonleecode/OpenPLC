/* Private v15 execution helpers, included only in the full Resource VM.
 * The validator tracks the active accumulator type. Keeping two registers
 * lets v1..v14 instructions retain their existing 32-bit arithmetic. */
static bool wide_instruction(uint8_t op, const uint8_t *p)
{
    if (op >= ABS_LINT && op <= EXP_LREAL) return true;
    if (op == CAST_VALUE || op == TRUNC_EXT) return (*p >> 4) >= LINT_SLOT || (*p & 15) >= LINT_SLOT;
    if ((op >= LOAD && op <= MAX_VALUE) || op == SELECT_VALUE || op == LIMIT_VALUE ||
        (op >= BIT_AND && op <= BIT_XOR) || op == MOD_VALUE)
        return slot_type(operand_bank(p[op == SELECT_VALUE])) >= LINT_SLOT;
    return false;
}

static uint64_t read_wide(const TzResource *vm, uint8_t arg, const uint8_t **p)
{
    const uint8_t *bytes = *p;
    if (arg & LITERAL) *p += 8;
    else {
        unsigned slot = slot_type(operand_bank(arg)), index = *(*p)++;
        bytes = effective(vm, slot, index, vm->state + vm->offsets[slot] + 8u * index);
    }
    return tz_u64(bytes);
}

static double as_lreal(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static int64_t as_lint(uint64_t bits)
{
    return bits <= INT64_MAX ? (int64_t)bits : -1 - (int64_t)~bits;
}

static bool wide_fault(TzResource *vm, uint8_t fault)
{
    vm->fault = fault;
    return false;
}

static bool store_lreal(TzResource *vm, uint64_t *wide, double value)
{
    memcpy(wide, &value, sizeof value);
    return finite_lreal(*wide) || wide_fault(vm, TZ_VM_OVERFLOW);
}

static bool cast_wide(TzResource *vm, uint8_t op, uint8_t signature, uint64_t *wide, int32_t *acc)
{
    unsigned from = signature >> 4, to = signature & 15;
    bool floating = from == REAL_SLOT || from == LREAL_SLOT;
    bool uns = from == ULINT_SLOT || from == LWORD_SLOT;
    int64_t s = from >= LINT_SLOT ? as_lint(*wide) : integer_value(*acc, from);
    double x = from == REAL_SLOT ? (double)as_real(*acc) : as_lreal(*wide);
    if (to == REAL_SLOT || to == LREAL_SLOT) {
        if (to == LREAL_SLOT)
            return store_lreal(vm, wide, floating ? x : uns ? (double)*wide : (double)s);
        if (floating && (x > FLT_MAX || x < -FLT_MAX)) return wide_fault(vm, TZ_VM_OVERFLOW);
        return store_real(vm, acc, floating ? (float)x : uns ? (float)*wide : (float)s);
    }
    if (floating) {
        /* Round ties to even independently of the host's rounding mode.
         * Binary64 values outside +/-2^52 already have no fractional part. */
        if (op != TRUNC_EXT && x > -0x1p52 && x < 0x1p52) {
            int64_t whole = (int64_t)x;
            double frac = x - (double)whole;
            if (frac > 0.5 || (frac == 0.5 && whole % 2)) ++whole;
            if (frac < -0.5 || (frac == -0.5 && whole % 2)) --whole;
            x = (double)whole;
        }
        if (to == ULINT_SLOT) {
            if (!(x > -1.0 && x < 0x1p64)) return wide_fault(vm, TZ_VM_OVERFLOW);
            *wide = (uint64_t)x;
            return true;
        }
        if (!(x >= -0x1p63 && x < 0x1p63)) return wide_fault(vm, TZ_VM_OVERFLOW);
        s = (int64_t)x;
    }
    if (to == ULINT_SLOT || to == LWORD_SLOT) {
        if (!uns && s < 0) return wide_fault(vm, TZ_VM_OVERFLOW);
        *wide = (uint64_t)s;
        return true;
    }
    if (uns && *wide > INT64_MAX) return wide_fault(vm, TZ_VM_OVERFLOW);
    if (to == LINT_SLOT) {
        *wide = (uint64_t)s;
        return true;
    }
    return store_integer(vm, acc, to, s);
}

static bool numeric_wide(uint8_t op, TzResource *vm, const uint8_t **p, uint64_t *wide,
                         int32_t *acc, uint8_t inputs)
{
    if (op == CAST_VALUE || op == TRUNC_EXT) return cast_wide(vm, op, *(*p)++, wide, acc);
    uint64_t a = *wide;
    if (op == ABS_LINT) {
        if (a == (UINT64_C(1) << 63)) return wide_fault(vm, TZ_VM_OVERFLOW);
        if (a > INT64_MAX) *wide = 0 - a;
        return true;
    }
    if (op == ABS_LREAL) { *wide &= INT64_MAX; return true; }
    if (op == NEG_LREAL) { *wide ^= UINT64_C(1) << 63; return true; }
    if (op >= SQRT_LREAL && op <= EXP_LREAL) {
        double x = as_lreal(a);
        if (op == SQRT_LREAL && x < 0) return wide_fault(vm, TZ_VM_SQRT_DOMAIN);
        return store_lreal(vm, wide, op == SQRT_LREAL ? sqrt(x) : op == SIN_LREAL ? sin(x) :
                           op == COS_LREAL ? cos(x) : exp(x));
    }
    if (op >= SHL_LWORD && op <= ROR_LWORD) {
        uint8_t arg = *(*p)++;
        int32_t count = (int32_t)read_number(vm, arg, p);
        if (count < 0) {
            vm->fault_index = count;
            vm->fault_count = 64;
            return wide_fault(vm, TZ_VM_SHIFT_RANGE);
        }
        unsigned n = (unsigned)count;
        if (op >= ROL_LWORD) n &= 63;
        if (!n) return true;
        if (n >= 64) *wide = 0;
        else if (op == SHL_LWORD) *wide = a << n;
        else if (op == SHR_LWORD) *wide = a >> n;
        else if (op == ROL_LWORD) *wide = (a << n) | (a >> (64 - n));
        else *wide = (a >> n) | (a << (64 - n));
        return true;
    }
    bool select = op == SELECT_VALUE && read_bit(vm, inputs, *(*p)++);
    uint8_t arg = *(*p)++;
    unsigned type = slot_type(operand_bank(arg));
    if (op == STORE) {
        tz_p64(vm->state + vm->offsets[type] + 8u * *(*p)++, a);
        return true;
    }
    uint64_t b = read_wide(vm, arg, p);
    if (op == LOAD || op == SELECT_VALUE) {
        if (op == LOAD || select) *wide = b;
        return true;
    }
    uint64_t upper = 0;
    if (op == LIMIT_VALUE) {
        arg = *(*p)++;
        upper = read_wide(vm, arg, p);
    }
    bool sign = type == LINT_SLOT, real = type == LREAL_SLOT;
    int64_t x = as_lint(a), y = as_lint(b);
    if ((op >= EQ && op <= MAX_VALUE) || op == LIMIT_VALUE) {
        bool less = real ? as_lreal(a) < as_lreal(b) : sign ? x < y : a < b;
        bool equal = real ? as_lreal(a) == as_lreal(b) : a == b;
        switch (op) {
        case EQ: *acc = equal; break;
        case NE: *acc = !equal; break;
        case LT: *acc = less; break;
        case LE: *acc = less || equal; break;
        case GT: *acc = !less && !equal; break;
        case GE: *acc = !less; break;
        case MIN_VALUE: if (!less && !equal) *wide = b; break;
        case MAX_VALUE: if (less) *wide = b; break;
        case LIMIT_VALUE:
            if (less || equal) *wide = b;
            else if (real ? as_lreal(a) >= as_lreal(upper) : sign ? x >= as_lint(upper) : a >= upper)
                *wide = upper;
            break;
        }
        return true;
    }
    if (real) {
        double left = as_lreal(a), right = as_lreal(b);
        if (op == DIV && right == 0.0) return wide_fault(vm, TZ_VM_DIV_ZERO);
        return store_lreal(vm, wide, op == ADD ? left + right : op == SUB ? left - right :
                           op == MUL ? left * right : left / right);
    }
    if (op == BIT_AND) *wide = a & b;
    else if (op == BIT_OR) *wide = a | b;
    else if (op == BIT_XOR) *wide = a ^ b;
    else if (op == MOD_VALUE) {
        if (!b || (sign && y == -1)) *wide = 0;
        else *wide = sign ? (uint64_t)(x % y) : a % b;
    } else if (op == DIV) {
        if (!b) return wide_fault(vm, TZ_VM_DIV_ZERO);
        if (sign && x == INT64_MIN && y == -1) return wide_fault(vm, TZ_VM_OVERFLOW);
        *wide = sign ? (uint64_t)(x / y) : a / b;
    } else {
        bool overflow;
        if (sign) {
            int64_t result;
            overflow = op == ADD ? __builtin_add_overflow(x, y, &result) :
                       op == SUB ? __builtin_sub_overflow(x, y, &result) :
                                   __builtin_mul_overflow(x, y, &result);
            *wide = (uint64_t)result;
        } else {
            overflow = op == ADD ? __builtin_add_overflow(a, b, wide) :
                       op == SUB ? __builtin_sub_overflow(a, b, wide) :
                                   __builtin_mul_overflow(a, b, wide);
        }
        if (overflow) return wide_fault(vm, TZ_VM_OVERFLOW);
    }
    return true;
}
