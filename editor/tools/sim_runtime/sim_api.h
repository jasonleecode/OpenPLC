#pragma once

#include <stddef.h>

typedef enum {
    SIM_VAR_BOOL,
    SIM_VAR_INT,
    SIM_VAR_DINT,
    SIM_VAR_REAL,
    SIM_VAR_LREAL
} SimVarType;

typedef struct {
    const char *name;
    SimVarType type;
    void *value;
    int forced;
    double forced_number;
    int traced;
    unsigned io; /* 0=ordinary; 1+n=DI; 101+n=DO */
} SimVar;

#ifdef SIM_WASM_BACKEND
extern SimVar *sim_vars;
extern size_t sim_var_count;
int sim_wasm_open(const char *path);
void sim_wasm_close(void);
const char *sim_wasm_error(void);
double sim_wasm_read(size_t index);
void sim_wasm_write(size_t index,double value);
#else
extern SimVar sim_vars[];
extern const size_t sim_var_count;
#endif
