#pragma once

#include <stddef.h>

typedef enum {
    SIM_VAR_BOOL,
    SIM_VAR_INT,
    SIM_VAR_DINT,
    SIM_VAR_REAL,
    SIM_VAR_LREAL,
    SIM_VAR_SINT, SIM_VAR_USINT, SIM_VAR_UINT, SIM_VAR_UDINT, SIM_VAR_LINT, SIM_VAR_ULINT,
    SIM_VAR_BYTE, SIM_VAR_WORD, SIM_VAR_DWORD, SIM_VAR_LWORD,
    SIM_VAR_TIME, SIM_VAR_DATE, SIM_VAR_TOD, SIM_VAR_DT, SIM_VAR_STRING
} SimVarType;

typedef struct {
    const char *name;
    SimVarType type;
    void *value;
    int forced;
    double forced_number;
    int traced;
    unsigned io; /* 0=ordinary; 1+n=DI; 101+n=DO */
    unsigned char *flags;
    void *forced_value;
} SimVar;

#ifdef SIM_WASM_BACKEND
extern SimVar *sim_vars;
extern size_t sim_var_count;
int sim_wasm_open(const char *path);
void sim_wasm_close(void);
const char *sim_wasm_error(void);
int sim_wasm_read_text(size_t index,char *text,size_t capacity);
int sim_wasm_write_text(size_t index,const char *text,int force);
void sim_wasm_release(size_t index);
#else
extern SimVar sim_vars[];
extern const size_t sim_var_count;
#endif
