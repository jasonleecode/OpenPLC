/* TiZi PC simulation runtime.
 *
 * The generated simulator links matiec output plus a generated sim_vars.c.
 * It speaks a small JSON-lines protocol over stdin/stdout so the editor can
 * run, pause, single-step, inspect and write PLC variables without hardware.
 */
#include "sim_api.h"
#include "sim_values.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

TIME __CURRENT_TIME;
BOOL __DEBUG = 0;

extern void config_init__(void);
extern void sim_bind_vars(void) __attribute__((weak));
static void print_error(const char *message);
extern void config_run__(unsigned long tick);
extern unsigned long long common_ticktime__;

static int g_running = 0;
static unsigned long g_tick = 0;
static unsigned long g_scan_time_us = 0;
static unsigned int g_interval_ms = 10;
static unsigned long g_next_scan_us;
static uint64_t g_time_ns;
static unsigned long g_request_id;
static const char *g_state = "Stopped";
static void print_status(void);
static void record_history(void);
static int condition_matches(void);
static void clear_history(void);
static SimVar *g_condition;
static char g_condition_op[8], g_condition_value[1024];
static int g_condition_hit;

static void update_time(void)
{
    g_time_ns += (uint64_t)g_interval_ms * 1000000ULL;
    __CURRENT_TIME.tv_sec = g_time_ns / 1000000000ULL;
    __CURRENT_TIME.tv_nsec = g_time_ns % 1000000000ULL;
}

static unsigned long monotonic_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long)ts.tv_sec * 1000000UL + (unsigned long)(ts.tv_nsec / 1000L);
}

static void json_escape(FILE *stream, const char *text)
{
    fputc('"', stream);
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*p == '"' || *p == '\\') {
            fputc('\\', stream);
            fputc(*p, stream);
        }
        else if (*p == '\n') {
            fputs("\\n", stream);
        }
        else if (*p == '\r') {
            fputs("\\r", stream);
        }
        else if (*p == '\t') {
            fputs("\\t", stream);
        }
        else if (*p >= 0x20) {
            fputc(*p, stream);
        }
    }
    fputc('"', stream);
}

static SimVar *find_var(const char *name)
{
    for (size_t i = 0; i < sim_var_count; i++) if (!strcmp(sim_vars[i].name, name)) return &sim_vars[i];
    return NULL;
}
static int read_text(const SimVar *v, char *text, size_t capacity)
{
#ifdef SIM_WASM_BACKEND
    return sim_wasm_read_text((size_t)(v - sim_vars), text, capacity);
#else
    return sim_value_read(v, text, capacity);
#endif
}
static int write_text(SimVar *v, const char *text, int force)
{
#ifdef SIM_WASM_BACKEND
    return sim_wasm_write_text((size_t)(v - sim_vars), text, force);
#else
    return sim_value_write(v, text, force);
#endif
}
static void release_var(SimVar *v)
{
#ifdef SIM_WASM_BACKEND
    sim_wasm_release((size_t)(v - sim_vars));
#else
    sim_value_release(v);
#endif
}
static void reply_start(int ok)
{
    printf("{\"id\":%lu,\"ok\":%s", g_request_id, ok ? "true" : "false");
}
static void reply_ok(void)
{
    reply_start(1);
    puts("}");
    fflush(stdout);
}

static int run_scan(void)
{
    update_time();
    unsigned long start = monotonic_us();
    config_run__(g_tick++);
    unsigned long end = monotonic_us();
    g_scan_time_us = end >= start ? end - start : 0;
#ifdef SIM_WASM_BACKEND
    if (sim_wasm_error()[0]) {
        g_running = 0;
        print_error(sim_wasm_error());
        return 0;
    }
#endif
    record_history();
    g_condition_hit = condition_matches();
    if (g_condition_hit) {
        g_running = 0;
        g_state = "Paused";
        if (!g_request_id) print_status();
    }
    return 1;
}

static void print_value(FILE *stream, const SimVar *var)
{
    char text[1024];
    if (!read_text(var, text, sizeof text)) {
        fputs("null", stream);
        return;
    }
    if (var->type == SIM_VAR_STRING || var->type == SIM_VAR_LINT || var->type == SIM_VAR_ULINT ||
        var->type == SIM_VAR_LWORD || (var->type >= SIM_VAR_TIME && var->type <= SIM_VAR_DT)) json_escape(stream, text);
    else if (!strcmp(text, "nan") || !strcmp(text, "inf") || !strcmp(text, "-inf")) fputs("null", stream);
    else fputs(text, stream);
}

static void print_var(FILE *stream, const SimVar *var)
{
    fputs("{\"name\":", stream);
    json_escape(stream, var->name);
    fputs(",\"type\":", stream);
    json_escape(stream, sim_type_name(var->type));
    fputs(",\"value\":", stream);
    print_value(stream, var);
    fprintf(stream, ",\"forced\":%s}", var->forced ? "true" : "false");
}

static void print_status(void)
{
    reply_start(1);
    printf(
        ",\"running\":%s,\"state\":\"%s\",\"tick\":%lu,\"scanTimeUs\":%lu,\"intervalMs\":%u,\"timeNs\":\"%" PRIu64 "\"}\n",
        g_running ? "true" : "false", g_state, g_tick, g_scan_time_us, g_interval_ms, g_time_ns);
    fflush(stdout);
}
static void print_error(const char *message)
{
    reply_start(0);
    fputs(",\"error\":", stdout);
    json_escape(stdout, message);
#ifdef SIM_WASM_BACKEND
    if (sim_wasm_error()[0]) fputs(",\"fatal\":true", stdout);
#endif
    puts("}");
    fflush(stdout);
}

static int extract_string(const char *line, const char *key, char *out, size_t out_size)
{
    char pattern[64];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char *p = strstr(line, pattern);
    if (!p) return 0;
    p = strchr(p + strlen(pattern), ':');
    if (!p) return 0;
    p++;
    while (isspace((unsigned char)*p)) p++;
    if (*p != '"') return 0;
    p++;
    size_t n = 0;
    while (*p && *p != '"') {
        if (n + 1 >= out_size) return 0;
        char c = *p++;
        if (c == '\\') {
            c = *p++;
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            else if (c == 'b') c = '\b';
            else if (c == 'f') c = '\f';
            else if (c != '"' && c != '\\' && c != '/') return 0;
        }
        if (!c) return 0;
        out[n++] = c;
    }
    if (*p != '"') return 0;
    out[n] = 0;
    return 1;
}

static int extract_number(const char *line, const char *key, double *out)
{
    char pattern[64];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char *p = strstr(line, pattern);
    if (!p) return 0;
    p = strchr(p + strlen(pattern), ':');
    if (!p) return 0;
    p++;
    while (isspace((unsigned char)*p)) p++;
    if (strncmp(p, "true", 4) == 0) {
        *out = 1.0;
        return 1;
    }
    if (strncmp(p, "false", 5) == 0) {
        *out = 0.0;
        return 1;
    }
    char *end = NULL;
    errno = 0;
    double value = strtod(p, &end);
    if (errno != 0 || end == p)
        return 0;
    *out = value;
    return 1;
}

static int command_is(const char *line, const char *cmd)
{
    char parsed[64];
    return extract_string(line, "cmd", parsed, sizeof(parsed)) && strcmp(parsed, cmd) == 0;
}

static void handle_read_vars(const char *line)
{
    char name[512];
    reply_start(1);
    printf(",\"tick\":%lu,\"vars\":[", g_tick);
    if (extract_string(line, "name", name, sizeof(name))) {
        SimVar *var = find_var(name);
        if (!var) {
            fputs("]}\n", stdout);
            fflush(stdout);
            return;
        }
        print_var(stdout, var);
    }
    else {
        for (size_t i = 0; i < sim_var_count; ++i) {
            if (i) putchar(',');
            print_var(stdout, &sim_vars[i]);
        }
    }
    fputs("]}\n", stdout);
    fflush(stdout);
}

static void handle_set_trace_variables(const char *line)
{
    clear_history();
    for (size_t i = 0; i < sim_var_count; ++i)
        sim_vars[i].traced = 0;

    const char *names = strstr(line, "\"names\"");
    if (names) {
        const char *p = strchr(names, '[');
        const char *end = p ? strchr(p, ']') : NULL;
        while (p && end && p < end) {
            while (p < end && *p != '"') p++;
            if (p >= end) break;
            p++;

            char name[512];
            size_t n = 0;
            while (p < end && *p && *p != '"' && n + 1 < sizeof(name)) {
                if (*p == '\\' && p[1])
                    p++;
                name[n++] = *p++;
            }
            name[n] = '\0';

            SimVar *var = find_var(name);
            if (var)
                var->traced = 1;
            while (p < end && *p != ',') p++;
        }
    }

    reply_ok();
}

static char *g_history[256];
static unsigned g_history_count, g_history_next, g_history_dropped;
static void clear_history(void)
{
    for (unsigned i = 0; i < 256; i++) {
        free(g_history[i]);
        g_history[i] = NULL;
    }
    g_history_count = g_history_next = g_history_dropped = 0;
}
static void record_history(void)
{
    int any = 0;
    for (size_t i = 0; i < sim_var_count; i++) if (sim_vars[i].traced) any = 1;
    if (!any) return;
    char *text = NULL;
    size_t length = 0;
    FILE *stream = open_memstream(&text, &length);
    if (!stream) return;
    fprintf(stream, "{\"tick\":%lu,\"timeNs\":\"%" PRIu64 "\",\"vars\":[", g_tick, g_time_ns);
    int first = 1;
    for (size_t i = 0; i < sim_var_count; i++) if (sim_vars[i].traced) {
            if (!first) fputc(',', stream);
            first = 0;
            print_var(stream, &sim_vars[i]);
        }
    fputs("]}", stream);
    fclose(stream);
    if (length > 65536) {
        free(text);
        g_history_dropped++;
        return;
    }
    free(g_history[g_history_next]);
    g_history[g_history_next] = text;
    g_history_next = (g_history_next + 1) % 256;
    if (g_history_count < 256) g_history_count++;
    else g_history_dropped++;
}
static void handle_trace_data(void)
{
    reply_start(1);
    printf(",\"tick\":%lu,\"dropped\":%u,\"history\":[", g_tick, g_history_dropped);
    const unsigned start = (g_history_next + 256 - g_history_count) % 256;
    for (unsigned i = 0; i < g_history_count; i++) {
        if (i) putchar(',');
        fputs(g_history[(start + i) % 256], stdout);
    }
    fputs("],\"vars\":[", stdout);
    int first = 1;
    for (size_t i = 0; i < sim_var_count; i++) if (sim_vars[i].traced) {
            if (!first) putchar(',');
            first = 0;
            print_var(stdout, &sim_vars[i]);
        }
    puts("]}");
    fflush(stdout);
}
static int condition_matches(void)
{
    if (!g_condition) return 0;
    char text[1024];
    if (!read_text(g_condition, text, sizeof text)) return 0;
    int cmp;
    if (g_condition->type == SIM_VAR_STRING) cmp = strcmp(text, g_condition_value);
    else if (g_condition->type == SIM_VAR_LINT) {
        int64_t a = strtoll(text, NULL, 10), b = strtoll(g_condition_value, NULL, 10);
        cmp = (a > b) - (a < b);
    }
    else if (g_condition->type == SIM_VAR_ULINT || g_condition->type == SIM_VAR_LWORD) {
        uint64_t a = strtoull(text, NULL, 10), b = strtoull(g_condition_value, NULL, 10);
        cmp = (a > b) - (a < b);
    }
    else {
        long double a = !strcmp(text, "true") ? 1 : strtold(text, NULL),
                    b = !strcmp(g_condition_value, "true") ? 1 : strtold(g_condition_value, NULL);
        if (!isfinite(a) || !isfinite(b)) return 0;
        cmp = (a > b) - (a < b);
    }
    if (!strcmp(g_condition_op, "==")) return cmp == 0;
    if (!strcmp(g_condition_op, "!=")) return cmp != 0;
    if (!strcmp(g_condition_op, ">=")) return cmp >= 0;
    if (!strcmp(g_condition_op, "<=")) return cmp <= 0;
    if (!strcmp(g_condition_op, ">")) return cmp > 0;
    if (!strcmp(g_condition_op, "<")) return cmp < 0;
    return 0;
}

static int extract_value(const char *line, char *value, size_t capacity)
{
    if (extract_string(line, "value", value, capacity)) return 1;
    const char *p = strstr(line, "\"value\"");
    if (!p || !(p = strchr(p, ':'))) return 0;
    do {
        p++;
    } while (isspace((unsigned char)*p));
    size_t n = 0;
    while (p[n] && p[n] != ',' && p[n] != '}' && !isspace((unsigned char)p[n])) n++;
    if (!n || n >= capacity) return 0;
    memcpy(value, p, n);
    value[n] = 0;
    return 1;
}
static void handle_write_var(const char *line, int force)
{
    char name[512], value[1024];
    if (!extract_string(line, "name", name, sizeof name) || !extract_value(line, value, sizeof value)) {
        print_error("Variable name and typed value required");
        return;
    }
    SimVar *var = find_var(name);
    if (!var) {
        print_error("Unknown variable");
        return;
    }
    if (!write_text(var, value, force)) {
        print_error("Invalid/out-of-range value, or variable is forced");
        return;
    }
#ifdef SIM_WASM_BACKEND
    if (sim_wasm_error()[0]) {
        print_error(sim_wasm_error());
        return;
    }
#endif
    reply_ok();
}

static void handle_condition(const char *line)
{
    char name[512], value[1024], op[8];
    if (!extract_string(line, "name", name, sizeof name)) {
        print_error("Condition variable required");
        return;
    }
    if (!name[0]) {
        g_condition = NULL;
        reply_ok();
        return;
    }
    SimVar *v = find_var(name);
    if (!v || !extract_string(line, "op", op, sizeof op) || !extract_value(line, value, sizeof value)) {
        print_error("Invalid pause condition");
        return;
    }
    if (strcmp(op,
               "==") &&
        strcmp(op, "!=") && strcmp(op, ">") && strcmp(op, "<") && strcmp(op, ">=") && strcmp(op, "<=")) {
        print_error("Invalid condition operator");
        return;
    }
    union {
        uint64_t align;
        char bytes[1024];
    }
    memory;
    unsigned char flags = 0;
    SimVar probe = *v;
    probe.name = NULL;
    probe.value = probe.forced_value = &memory;
    probe.flags = &flags;
    if (!sim_value_write(&probe, value, 0) || !sim_value_read(&probe, g_condition_value, sizeof g_condition_value)) {
        print_error("Invalid condition value");
        return;
    }
    g_condition = v;
    strcpy(g_condition_op, op);
    g_condition_hit = 0;
    reply_ok();
}

static void handle_release_force(const char *line)
{
    char name[512];
    if (!extract_string(line, "name", name, sizeof(name))) {
        print_error("releaseForce requires name");
        return;
    }
    SimVar *var = find_var(name);
    if (!var) {
        print_error("unknown variable");
        return;
    }
    release_var(var);
    reply_ok();
}

static int handle_command(char *line)
{
    double id = 0;
    extract_number(line, "id", &id);
    g_request_id = (unsigned long)id;
#ifdef SIM_WASM_BACKEND
    if (sim_wasm_error()[0] && !command_is(line, "reset") && !command_is(line, "init") && !command_is(line, "quit")) {
        print_error(sim_wasm_error());
        return 1;
    }
#endif
    if (command_is(line, "hello")) {
#ifdef SIM_WASM_BACKEND
        const char *backend = "XCODE/WASM";
#else
        const char *backend = "NCC";
#endif
        reply_start(1);
        printf(",\"name\":\"TiZi SmartSim\",\"version\":2,\"backend\":\"%s\",\"varCount\":%zu}\n", backend,
               sim_var_count);
        fflush(stdout);
    }
    else if (command_is(line, "init") || command_is(line, "reset")) {
        clear_history();
        g_condition_hit = 0;
        for (size_t i = 0; i < sim_var_count; i++) release_var(&sim_vars[i]);
        __CURRENT_TIME.tv_sec = 0;
        __CURRENT_TIME.tv_nsec = 0;
        g_time_ns = 0;
        config_init__();
        if (sim_bind_vars) sim_bind_vars();
#ifdef SIM_WASM_BACKEND
        if (sim_wasm_error()[0]) {
            print_error(sim_wasm_error());
            return 1;
        }
#endif
        g_tick = 0;
        g_scan_time_us = 0;
        g_running = 0;
        g_state = "Stopped";
        print_status();
    }
    else if (command_is(line, "start")) {
        double interval = 0.0;
        if (extract_number(line, "intervalMs", &interval) && interval > 0.0)
            g_interval_ms = (unsigned int)interval;
        g_running = 1;
        g_state = "Running";
        g_next_scan_us = monotonic_us() + (unsigned long)g_interval_ms * 1000UL;
        print_status();
    }
    else if (command_is(line, "pause")) {
        g_running = 0;
        g_state = "Paused";
        print_status();
    }
    else if (command_is(line, "stop")) {
        g_running = 0;
        g_state = "Stopped";
        print_status();
    }
    else if (command_is(line, "quit")) {
        return 0;
    }
    else if (command_is(line, "step")) {
        g_running = 0;
        g_state = "Paused";
        if (run_scan()) print_status();
    }
    else if (command_is(line, "status")) {
        print_status();
    }
    else if (command_is(line, "readVars")) {
        handle_read_vars(line);
    }
    else if (command_is(line, "setTraceVariables")) {
        handle_set_trace_variables(line);
    }
    else if (command_is(line, "traceData")) {
        handle_trace_data();
    }
    else if (command_is(line, "setCondition")) {
        handle_condition(line);
    }
    else if (command_is(line, "writeVar")) {
        handle_write_var(line, 0);
    }
    else if (command_is(line, "forceVar")) {
        handle_write_var(line, 1);
    }
    else if (command_is(line, "releaseForce")) {
        handle_release_force(line);
    }
    else {
        print_error("unknown command");
    }
    return 1;
}

int main(int argc, char **argv)
{
    /* select() must see every queued command, not lose it in stdio read-ahead. */
    setvbuf(stdin, NULL, _IONBF, 0);
#ifdef SIM_WASM_BACKEND
    if (argc != 2 || !sim_wasm_open(argv[1])) {
        print_error(sim_wasm_error()[0] ? sim_wasm_error() : "WASM image path required");
        sim_wasm_close();
        return 1;
    }
#else
    (void)argc;
    (void)argv;
    config_init__();
    if (sim_bind_vars) sim_bind_vars();
#endif
    unsigned int default_ms = (unsigned int)(common_ticktime__ / 1000000ULL);
    if (default_ms > 0)
        g_interval_ms = default_ms;

    char line[4096];
    int alive = 1;
    while (alive) {
        unsigned long now = monotonic_us();
        if (g_running && now >= g_next_scan_us) {
            g_request_id = 0;
            run_scan();
            g_next_scan_us = monotonic_us() + (unsigned long)g_interval_ms * 1000UL;
        }
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(STDIN_FILENO, &rfds);

        struct timeval tv;
        now = monotonic_us();
        unsigned long wait_us = g_running ? (g_next_scan_us > now ? g_next_scan_us - now : 0) : 1000000UL;
        tv.tv_sec = (time_t)(wait_us / 1000000UL);
        tv.tv_usec = (suseconds_t)(wait_us % 1000000UL);

        int ready = select(STDIN_FILENO + 1, &rfds, NULL, NULL, &tv);
        if (ready > 0 && FD_ISSET(STDIN_FILENO, &rfds)) {
            if (!fgets(line, sizeof(line), stdin))
                break;
            alive = handle_command(line);
        }
    }

#ifdef SIM_WASM_BACKEND
    sim_wasm_close();
#endif
    clear_history();
    reply_start(1);
    fputs(",\"closed\":true}\n", stdout);
    fflush(stdout);
    return 0;
}
