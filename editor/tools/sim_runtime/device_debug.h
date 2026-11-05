/* Shared generated-code debug endpoint. No per-symbol RAM table; names stay in Flash. */
#ifndef TIZI_DEVICE_DEBUG_H
#define TIZI_DEVICE_DEBUG_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
#include "iec_types_all.h"
typedef struct {
    const char *name;
    void *value, *forced;
    unsigned char *flags;
    uint16_t size;
    uint8_t type;
} TiziDebugSymbol;
static int tizi_debug_symbol(uint16_t index, TiziDebugSymbol *out);
static uint16_t tizi_condition_index = UINT16_MAX;
static uint8_t tizi_condition_op, tizi_condition_value[128];
static int tizi_value_valid(const TiziDebugSymbol *s, const uint8_t *b)
{
    if (s->type == 0) return b[0] <= 1;
    if (s->type == 3) {
        float v;
        memcpy(&v, b, 4);
        return isfinite(v);
    }
    if (s->type == 4) {
        double v;
        memcpy(&v, b, 8);
        return isfinite(v);
    }
    if (s->type == 19) return b[0] <= 126 && b[0] < s->size;
    return 1;
}
static int tizi_compare(const TiziDebugSymbol *s, const uint8_t *a, const uint8_t *b)
{
#define CMP(T) do { T x, y; memcpy(&x, a, sizeof x); memcpy(&y, b, sizeof y); return (x > y) - (x < y); } while (0)
    switch (s->type) {
    case 0: case 6: case 11: CMP(uint8_t);
    case 1: CMP(int16_t);
    case 2: CMP(int32_t);
    case 3: CMP(float);
    case 4: CMP(double);
    case 5: CMP(int8_t);
    case 7: case 12: CMP(uint16_t);
    case 8: case 13: CMP(uint32_t);
    case 9: CMP(int64_t);
    case 10: case 14: CMP(uint64_t);
    case 15: case 16: case 17: case 18: {
        IEC_TIME x, y;
        memcpy(&x, a, sizeof x);
        memcpy(&y, b, sizeof y);
        if (x.tv_sec != y.tv_sec) return (x.tv_sec > y.tv_sec) - (x.tv_sec < y.tv_sec);
        return (x.tv_nsec > y.tv_nsec) - (x.tv_nsec < y.tv_nsec);
    }
    case 19: {
        unsigned n = a[0] < b[0] ? a[0] : b[0];
        int c = memcmp(a + 1, b + 1, n);
        return c ? c : ((a[0] > b[0]) - (a[0] < b[0]));
    }
    default: return 0;
    }
#undef CMP
}
/* Input/output share a <= 264-byte buffer. 0x28 is internal scan-boundary evaluation. */
static int tizi_debug_dispatch(uint8_t op, uint16_t index, uint8_t *buf, uint16_t *len)
{
    TiziDebugSymbol s;
    if (op == 0x29) {
        for(uint16_t j=0;j<TIZI_DEBUG_COUNT;j++)if(tizi_debug_symbol(j,&s) && s.flags)*s.flags &= ~__IEC_FORCE_FLAG;
        tizi_condition_index=UINT16_MAX;*len=0;return 1;
    }
    if (op == 0x20) {
        buf[0] = 1;
        buf[1] = 11;
        buf[2] = TIZI_DEBUG_COUNT & 255;
        buf[3] = TIZI_DEBUG_COUNT >> 8;
        memcpy(buf + 4, tizi_build_id, 32);
        *len = 36;
        return 1;
    }
    if (op == 0x27 && index == UINT16_MAX) {
        tizi_condition_index = UINT16_MAX;
        *len = 0;
        return 1;
    }
    if (op == 0x28) index = tizi_condition_index;
    if (!tizi_debug_symbol(index, &s) || !s.value || !s.flags) return 0;
    const uint8_t *value = (*s.flags & __IEC_FORCE_FLAG) ? s.forced : s.value;
    if (op == 0x26) {
        size_t n = strlen(s.name);
        if (n > 250) return 0;
        buf[0] = s.type;
        buf[1] = s.size & 255;
        buf[2] = s.size >> 8;
        memcpy(buf + 3, s.name, n);
        *len = n + 3;
        return 1;
    }
    if (op == 0x21) {
        buf[0] = !!(*s.flags & __IEC_FORCE_FLAG);
        memcpy(buf + 1, value, s.size);
        *len = s.size + 1;
        return 1;
    }
    if (op == 0x28) {
        int c = tizi_compare(&s, value, tizi_condition_value);
        return tizi_condition_op == 0 ? c == 0 : tizi_condition_op == 1 ? c != 0 : tizi_condition_op == 2 ? c >
               0 : tizi_condition_op == 3 ? c >= 0 : tizi_condition_op == 4 ? c < 0 : c <= 0;
    }
    if (op == 0x27) {
        if (*len != s.size + 1 || buf[0] > 5 || s.size > sizeof tizi_condition_value ||
            !tizi_value_valid(&s, buf + 1)) return 0;
        tizi_condition_op = buf[0];
        memcpy(tizi_condition_value, buf + 1, s.size);
        tizi_condition_index = index;
        *len = 0;
        return 1;
    }
    if (strstr(s.name, ".TIZI_DEBUG_")) return 0; /* Instrumentation is read-only. */
    if (op == 0x24) {
        *s.flags &= ~__IEC_FORCE_FLAG;
        *len = 0;
        return 1;
    }
    if (op != 0x22 && op != 0x23) return 0;
    if (*len != s.size || !tizi_value_valid(&s, buf)) return 0;
    if (op == 0x22 && (*s.flags & __IEC_FORCE_FLAG)) return 0;
    memcpy(s.value, buf, s.size);
    if (op == 0x23) {
        memcpy(s.forced, buf, s.size);
        *s.flags |= __IEC_FORCE_FLAG;
    }
    *len = 0;
    return 1;
}
#endif
