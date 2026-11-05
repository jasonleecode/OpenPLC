/* Lossless IEC values shared by the native simulator and its WASM module. */
#pragma once
#include "sim_api.h"
#include "iec_types_all.h"
#include <errno.h>
#include <float.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline const char *sim_type_name(SimVarType t)
{
    static const char *names[] =
    {"BOOL", "INT", "DINT", "REAL", "LREAL", "SINT", "USINT", "UINT", "UDINT", "LINT", "ULINT", "BYTE", "WORD", "DWORD",
     "LWORD", "TIME", "DATE", "TOD", "DT", "STRING"};
    return (unsigned)t < sizeof(names) / sizeof(*names) ? names[t] : "UNKNOWN";
}
static inline void *sim_value_address(const SimVar *v)
{
    return v->flags && (*v->flags & __IEC_FORCE_FLAG) && v->forced_value ? v->forced_value : v->value;
}
static inline int sim_value_read(const SimVar *v, char *out, size_t capacity)
{
    const void *p = sim_value_address(v);
    int n = -1;
    if (!p || !capacity) return 0;
    switch (v->type) {
    case SIM_VAR_BOOL: n = snprintf(out, capacity, "%s", *(const IEC_BOOL*)p ? "true" : "false");
        break;
#define SIGNED(T) case SIM_VAR_ ## T: n = snprintf(out, capacity, "%" PRId64, (int64_t)*(const IEC_ ## T*)p); break;
        SIGNED(SINT) SIGNED(INT) SIGNED(DINT) SIGNED(LINT)
#undef SIGNED
#define UNSIGNED(T) case SIM_VAR_ ## T: n = snprintf(out, capacity, "%" PRIu64, (uint64_t)*(const IEC_ ## T*)p); break;
        UNSIGNED(USINT) UNSIGNED(UINT) UNSIGNED(UDINT) UNSIGNED(ULINT) UNSIGNED(BYTE) UNSIGNED(WORD) UNSIGNED(DWORD)
        UNSIGNED(LWORD)
#undef UNSIGNED
    case SIM_VAR_REAL: n = snprintf(out, capacity, "%.9g", (double)*(const IEC_REAL*)p);
        break;
    case SIM_VAR_LREAL: n = snprintf(out, capacity, "%.17g", *(const IEC_LREAL*)p);
        break;
    case SIM_VAR_TIME: case SIM_VAR_DATE: case SIM_VAR_TOD: case SIM_VAR_DT: {
        const IEC_TIME *t = p;
        n = snprintf(out, capacity, "%" PRId64, (int64_t)((int64_t)t->tv_sec * 1000000000LL + t->tv_nsec));
        break;
    }
    case SIM_VAR_STRING: {
        const IEC_STRING *s = p;
        size_t len = (size_t)s->len;
        if (len > STR_MAX_LEN || len >= capacity) return 0;
        memcpy(out, s->body, len);
        out[len] = 0;
        return 1;
    }
    }
    return n >= 0 && (size_t)n < capacity;
}
/* TIME/DATE/TOD/DT use exact signed nanoseconds on the wire. */
static inline int sim_value_write(SimVar *v, const char *text, int force)
{
    if (v->name && strstr(v->name, ".TIZI_DEBUG_")) return 0;
    union {
        int64_t i;
        uint64_t u;
        double d;
        IEC_STRING s;
        IEC_TIME t;
        uint8_t raw[sizeof(IEC_STRING) + sizeof(IEC_TIME)];
    }
    value;
    size_t size = 0;
    char *end = NULL;
    errno = 0;
    memset(&value, 0, sizeof value);
    if (v->type == SIM_VAR_STRING) {
        size_t n = strlen(text);
        if (n > STR_MAX_LEN) return 0;
        value.s.len = n;
        memcpy(value.s.body, text, n);
        size = sizeof(IEC_STRING);
    }
    else if (v->type == SIM_VAR_BOOL) {
        if (!strcmp(text, "true") || !strcmp(text, "1")) value.raw[0] = 1;
        else if (strcmp(text, "false") && strcmp(text, "0")) return 0;
        size = sizeof(IEC_BOOL);
    }
    else if (v->type == SIM_VAR_REAL || v->type == SIM_VAR_LREAL) {
        double x = strtod(text, &end);
        if (errno || end == text || *end || !isfinite(x)) return 0;
        if (v->type == SIM_VAR_REAL) {
            if (fabs(x) > FLT_MAX) return 0;
            IEC_REAL f = x;
            memcpy(value.raw, &f, sizeof f);
            size = sizeof f;
        }
        else {
            value.d = x;
            size = sizeof(double);
        }
    }
    else{
        int is_unsigned = v->type == SIM_VAR_USINT || v->type == SIM_VAR_UINT || v->type == SIM_VAR_UDINT ||
                          v->type == SIM_VAR_ULINT || (v->type >= SIM_VAR_BYTE && v->type <= SIM_VAR_LWORD);
        if (is_unsigned) {
            if (*text == '-') return 0;
            uint64_t x = strtoull(text, &end, 10);
            if (errno || end == text || *end) return 0;
#define U(T, MAX) case SIM_VAR_ ## T: {if (x > (MAX)) return 0; IEC_ ## T y = x; memcpy (value.raw, &y, sizeof y); \
                                       size = sizeof y; break; \
}
            switch (v->type) {
                U(USINT, UINT8_MAX) U(UINT, UINT16_MAX) U(UDINT, UINT32_MAX) U(ULINT, UINT64_MAX) U(BYTE, UINT8_MAX) U(
                    WORD, UINT16_MAX) U(DWORD, UINT32_MAX) U(LWORD, UINT64_MAX) default: return 0;
            }
#undef U
        }
        else{
            int64_t x = strtoll(text, &end, 10);
            if (errno || end == text || *end) return 0;
#define S(T, MIN, MAX) case SIM_VAR_ ## T: {if (x < (MIN) || x > (MAX)) return 0; IEC_ ## T y = x; \
                                            memcpy (value.raw, &y, sizeof y); size = sizeof y; break;}
            switch (v->type) {
                S(SINT, INT8_MIN, INT8_MAX) S(INT, INT16_MIN, INT16_MAX) S(DINT, INT32_MIN, INT32_MAX) S(LINT,
                                                                                                         INT64_MIN,
                                                                                                         INT64_MAX)
            case SIM_VAR_TIME: case SIM_VAR_DATE: case SIM_VAR_TOD: case SIM_VAR_DT:
                value.t.tv_sec = x / 1000000000LL;
                value.t.tv_nsec = x % 1000000000LL;
                size = sizeof(IEC_TIME);
                break;
            default: return 0;
            }
#undef S
        }
    }
    if (!v->value || (force && !v->flags)) return 0;
    if (!force && v->flags && (*v->flags & __IEC_FORCE_FLAG)) return 0;
    memcpy(v->value, &value, size);
    if (force) {
        if (v->forced_value) memcpy(v->forced_value, &value, size);
        *v->flags |= __IEC_FORCE_FLAG;
        v->forced = 1;
    }
    return 1;
}
static inline void sim_value_release(SimVar *v)
{
    if (v->flags) *v->flags &= (uint8_t) ~__IEC_FORCE_FLAG;
    v->forced = 0;
}
