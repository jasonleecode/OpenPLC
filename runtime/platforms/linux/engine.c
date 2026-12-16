#define _GNU_SOURCE
#include "host.h"
#include "tizi_abi.h"
#include "tizi_resource.h"
#ifdef TIZI_WITH_UCODE
#include <openssl/sha.h>
#include <time.h>
static bool utc_ms(void *context, uint64_t *value)
{
    (void)context;
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts)) return false;
    *value = (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    return true;
}
#include "retain.h"
#include "deployment.h"
#endif
#ifdef TIZI_WITH_XCODE
#include "app/xcode_runner.h"
#endif
#include <sys/socket.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <unistd.h>
#include <signal.h>
#include <poll.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

typedef struct {
    uint8_t op, ok, inputs, outputs;
    uint16_t index, length;
    uint64_t ms;
    uint8_t data[264];
    uint16_t words[TZ_IO_WORDS];
} Rpc;
static uint32_t clock_ms;
static uint8_t inputs, outputs;
static uint32_t get_tick(void)
{
    return clock_ms;
}
static bool get_di(uint8_t n)
{
    return n < 4 && (inputs & (1u << n));
}
static void set_do(uint8_t n, bool on)
{
    if (n < 4) {
        if (on) outputs |= (uint8_t)(1u << n);
        else outputs &= (uint8_t) ~(1u << n);
    }
}
static void puts_log(const char*s)
{
    (void)s;                                /* PLC logs must never enter the framed transport. */
}
uint64_t tz_host_now(void*unused)
{
    (void)unused;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}
static bool module_debug(uint8_t mode, const UserLogic_t*u, uint8_t op, uint16_t index, uint8_t*b, uint16_t*n)
{
    if (mode == 1) return u->debug && u->debug(op, index, b, n);
    if (mode == TZ_MODE_UCODE) return false; /* v1 has no symbol table */
#ifdef TIZI_WITH_XCODE
    return xcode_debug_request(op, index, b, n);
#else
    (void)op;
    (void)index;
    (void)b;
    (void)n;
    return false;
#endif
}
static void worker(int fd, const char*path, uint8_t mode, const char *store, unsigned watchdog_ms, struct TzPackage *old)
{
    /* Isolate faults/hangs in user code. The parent remains the transport/scheduling supervisor. */
    for (int i = 3; i < 4096; i++) if (i != fd) close(i);
    signal(SIGPIPE, SIG_DFL);
    void*module = NULL;
    const UserLogic_t*u = NULL;
#ifdef TIZI_WITH_UCODE
    /* Leave time for the worker to report the fault before the RPC watchdog. */
    const TzScanLimits limits = {.now_us = tz_host_now,
        .timeout_us = watchdog_ms * 500u < TZ_SCAN_TIMEOUT_US ? watchdog_ms * 500u : TZ_SCAN_TIMEOUT_US};
    TzResource vm = {0};
    TzProfile profile = {0};
    TzDeviceIO io = {0};
    TzForces forces = {0};
    TzExecution execution = {0};
    TzRetainFile retain = {.store = store};
    uint8_t digest[SHA256_DIGEST_LENGTH], prior_q = 0, prior_m = 0;
    /* One forked worker owns one VM. Keep the full image off its stack. */
    static uint8_t resource[TZ_RESOURCE_MAX_IMAGE + 1], state[TZ_RESOURCE_MAX_STATE];
#else
    (void)old;
    (void)watchdog_ms;
    (void)store;
#endif
#ifdef TIZI_WITH_XCODE
    uint8_t *image = NULL;
    size_t size = 0;
#endif
    SystemAPI_t api = {
        get_tick, puts_log, set_do, get_di
    };
    Rpc reply;
    memset(&reply, 0, sizeof reply);
    if (mode == 1) {
        module = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (!module) goto done;
        u = dlsym(module, "tizi_user_api");
        uint32_t (*period)(void) = dlsym(module, "tizi_period_ms");
        if (!u || u->magic != USER_LOGIC_MAGIC || u->version != 2 || !u->setup || !u->loop || !u->debug || !period ||
            u->di_count > 4 || u->do_count > 4) goto done;
        u->setup(&api);
        reply.ms = period();
    }
#ifdef TIZI_WITH_UCODE
    else if (mode == TZ_MODE_UCODE) {
        TzPackage pkg;
        if (!tz_package_open(&pkg, path)) goto done;
        size_t length = pkg.length;
        memcpy(resource, pkg.image, length);
        TzFirmwareError missing;
        TzResourceResult result = tz_resource_load_bound(&vm, resource, length, 4, 4, state, sizeof state,
                                                         tz_firmware_default(), &missing);
        vm.rtc_ms = utc_ms;
        vm.profile = &profile;
        vm.device_io = &io;
        if (result == TZ_RES_FIRMWARE)
            fprintf(stderr, "UCODE requires %s (0x%04x) ABI v%u with matching signature and state size\n",
                    missing.name ? missing.name : "unknown firmware block", missing.id, missing.version);
        if (result != TZ_RES_OK) goto done;
        if (!SHA256(resource, length, digest)) goto done;
        reply.index = tz_retain_restore(&retain, &vm);
        uint16_t copied;
        if (!tz_migrate_slots(&vm, pkg.rows, pkg.count, old ? &old->vm : NULL,
                              old ? old->rows : NULL, old ? old->count : 0, &copied)) goto done;
        tz_p16(reply.data, copied);
        free(pkg.data);
        prior_m = state[1];
        reply.ms = vm.period_ms;
    }
#endif
    else {
#ifdef TIZI_WITH_XCODE
        FILE*f = fopen(path, "rb");
        if (!f) goto done;
        fseek(f, 0, SEEK_END);
        long length = ftell(f);
        rewind(f);
        if (length < 16 || length > 1048576) {
            fclose(f);
            goto done;
        }
        size = (size_t)length;
        image = malloc(size);
        if (!image || fread(image, 1, size, f) != size) {
            fclose(f);
            goto done;
        }
        fclose(f);
        uint32_t period;
        if (!xcode_runner_load(image, size, &api) || !xcode_runner_period(&period)) goto done;
        reply.ms = period;
#else
        goto done;
#endif
    }
    if (!reply.ms || reply.ms > 65535) goto done;
    uint16_t n = 0;
    if (mode != TZ_MODE_UCODE && (!module_debug(mode, u, 0x20, 0, reply.data, &n) || n != 36)) goto done;
    reply.ok = 1;
    reply.length = n;
    if (send(fd, &reply, sizeof reply, MSG_NOSIGNAL) != (ssize_t)sizeof reply) goto done;
    for (;;) {
        Rpc q;
        if (recv(fd, &q, sizeof q, 0) != (ssize_t)sizeof q) break;
        reply = q;
        reply.ok = 0;
        if (q.length > 264) break;
#ifdef TIZI_WITH_UCODE
        /* Private supervisor RPC. Never expose the raw state through the wire protocol. */
        if (q.op == 4 && mode == TZ_MODE_UCODE && q.index < vm.state_size) {
            reply.length = vm.state_size - q.index;
            if (reply.length > sizeof reply.data) reply.length = sizeof reply.data;
            memcpy(reply.data, vm.state + q.index, reply.length);
            reply.ok = 1;
        } else
#endif
        if (q.op == 1) {
            clock_ms = (uint32_t)q.ms;
            if (mode != TZ_MODE_UCODE) inputs = q.inputs;
            if (mode == 1) {
                u->loop();
                reply.ok = 1;
            }
#ifdef TIZI_WITH_UCODE
            else if (mode == TZ_MODE_UCODE) {
                uint8_t sample = tz_execution_pending(&execution) ? execution.inputs : q.inputs;
                uint8_t old_q = tz_resource_debug_bits(&vm, TZ_EDIT_Q, state[0]);
                uint8_t old_m = tz_resource_debug_bits(&vm, TZ_EDIT_M, state[1]);
                if (!tz_execution_pending(&execution)) {
                    memcpy(io.input, q.words, sizeof io.input);
                    memset(io.output, 0, sizeof io.output);
                }
                reply.ok = tz_resource_execute(&vm, clock_ms, sample, &outputs, &limits, &execution);
                reply.data[0] = execution.reason;
                memset(reply.words, 0, sizeof reply.words);
                if (reply.ok && !tz_execution_pending(&execution))
                    memcpy(reply.words, io.output, sizeof reply.words);
                if (tz_execution_pending(&execution)) outputs = 0;
                else if (reply.ok) {
                    inputs = sample;
                    prior_q = old_q;
                    prior_m = old_m;
                }
                if (reply.ok && !tz_execution_pending(&execution) && vm.retain && !tz_retain_save(&retain, &vm)) {
                    fprintf(stderr, "UCODE RETAIN storage failure, stopping worker\n");
                    reply.ok = 0;
                    outputs = 0;
                }
                if (!reply.ok && vm.fault) {
                    // The RPC completed. Keep this worker for fault inspection and reset.
                    reply.ok = 1;
                    tz_resource_clear_forces(&vm);
                    reply.index = vm.fault;
                    outputs = 0;
                }
            }
#endif
#ifdef TIZI_WITH_XCODE
            else reply.ok = xcode_runner_loop(clock_ms);
#endif
            reply.outputs = outputs;
        }
        else if (q.op == 2) {
            clock_ms = 0;
            outputs = 0;
            if (mode == 1) {
                u->setup(&api);
                reply.ok = 1;
            }
#ifdef TIZI_WITH_UCODE
            else if (mode == TZ_MODE_UCODE) {
                if (vm.retain && !tz_retain_clear(store)) goto done;
                retain.size = 0;
                if (!tz_resource_restart(&vm, &execution, TZ_COLD_START, NULL, 0)) goto done;
                inputs = prior_q = 0;
                prior_m = vm.initial_memory;
                reply.ok = 1;
            }
#endif
#ifdef TIZI_WITH_XCODE
            else reply.ok = xcode_runner_load(image, size, &api);
#endif
        }
        else if (q.op == 3) {
#ifdef TIZI_WITH_UCODE
            if (mode == TZ_MODE_UCODE && q.inputs == 0x20) {
                reply.data[0] = 1;
                reply.data[1] = TZ_DEBUG_UCODE | TZ_DEBUG_UCODE_FAULT | TZ_DEBUG_UCODE_EDIT | TZ_DEBUG_UCODE_EXEC | TZ_DEBUG_UCODE_FRAME | 0x0b;
                tz_p16(reply.data + 2, 0);
                memcpy(reply.data + 4, digest, sizeof digest);
                reply.length = 36;
                reply.ok = 1;
            } else if (mode == TZ_MODE_UCODE && q.inputs == TZ_UCODE_TIMING && q.index <= vm.task_count) {
                const TzTiming *stats = q.index ? &profile.tasks[q.index-1] : &profile.scan;
                const uint64_t values[] = {stats->count, stats->last_us, stats->min_us, stats->max_us,
                    stats->count ? stats->total_us/stats->count : 0, stats->jitter_us, stats->overruns};
                for (unsigned i = 0; i < 7; ++i) tz_p64(reply.data + 8*i, values[i]);
                reply.length = 56;
                reply.ok = 1;
            } else if (mode == TZ_MODE_UCODE && q.inputs == 0x25 && (q.index == 2 || q.index == 3)) {
                reply.ok = tz_resource_restart(&vm, &execution, q.index == 2 ? TZ_WARM_START : TZ_HOT_START,
                                               retain.saved, retain.size);
                if (reply.ok) {
                    if (q.index == 2) clock_ms = 0;
                    inputs = prior_q = outputs = 0;
                    prior_m = state[1];
                }
            } else if (mode == TZ_MODE_UCODE && q.inputs == 0x29) {
                tz_resource_clear_forces(&vm);
                reply.ok = 1;
            } else if (mode == TZ_MODE_UCODE && q.inputs == 0x27 && q.index == UINT16_MAX) {
                memset(&execution, 0, sizeof execution);
                reply.ok = 1;
            } else if (mode == TZ_MODE_UCODE && q.inputs == TZ_UCODE_DEBUG &&
                       q.length >= 33 && !memcmp(q.data, digest, sizeof digest)) {
                if (q.length == 33 && q.data[32] == TZ_EXEC_DETAILS) {
                    reply.data[32] = execution.reason;
                    tz_p16(reply.data + 33, execution.pc);
                    reply.data[35] = execution.count;
                    tz_p32(reply.data + 36, tz_execution_pending(&execution) ? (uint32_t)execution.acc : 0);
                    tz_p64(reply.data + 40, tz_execution_pending(&execution) ? execution.wide : 0);
                    for (unsigned i = 0; i < execution.count; ++i)
                        tz_p16(reply.data + 48 + 2*i, execution.points[i]);
                    for (unsigned i = 0; i < execution.conditional_count; ++i)
                        tz_p16(reply.data + 48 + 2*(execution.count + i), execution.conditional[i]);
                    reply.length = 48 + 2*(execution.count + execution.conditional_count);
                    reply.ok = 1;
                } else if (q.length == 33 && q.data[32] == TZ_EXEC_QUERY) {
                    reply.data[32] = execution.reason;
                    tz_p16(reply.data + 33, execution.pc);
                    for (unsigned i = 0; i < execution.count; ++i)
                        tz_p16(reply.data + 35 + 2*i, execution.points[i]);
                    reply.length = 35 + 2*execution.count;
                    reply.ok = 1;
                } else {
                    reply.length = 0;
                    reply.ok = tz_execution_configure(&vm, &execution, q.data + 32, q.length - 32);
                }
            } else if (mode == TZ_MODE_UCODE && q.inputs == TZ_UCODE_EDIT &&
                       !tz_execution_pending(&execution) &&
                       q.length >= 35 && !memcmp(q.data, digest, sizeof digest)) {
                vm.forces = &forces;
                reply.ok = tz_resource_edit(&vm, q.data + 32, q.length - 32, reply.data, &reply.length);
            } else if (mode == TZ_MODE_UCODE && q.inputs == TZ_UCODE_FAULT && vm.fault) {
                memcpy(reply.data, digest, sizeof digest);
                reply.data[32] = vm.fault;
                tz_p16(reply.data + 33, vm.fault_pc);
                reply.length = 35;
                if (tz_resource_fault_detail(vm.fault)) {
                    tz_p32(reply.data + 35, (uint32_t)vm.fault_index);
                    reply.data[39] = vm.fault_count;
                    reply.length = 40;
                }
                reply.ok = 1;
            } else if (mode == TZ_MODE_UCODE && (q.inputs == TZ_UCODE_CAPTURE ||
                       (q.inputs == TZ_UCODE_FRAME && tz_execution_pending(&execution) &&
                        (q.index || (q.length == 34 && !memcmp(q.data, digest, sizeof digest) &&
                                     tz_u16(q.data + 32) == execution.pc))))) {
                /* Collect the whole image between commands, never mixing frames. */
                const bool frame = q.inputs == TZ_UCODE_FRAME;
                if (!q.index) {
                    memcpy(reply.data, digest, sizeof digest);
                    reply.data[32] = tz_resource_debug_bits(&vm, TZ_EDIT_I, frame ? execution.inputs : inputs);
                    reply.data[33] = frame ? tz_resource_debug_bits(&vm, TZ_EDIT_Q, state[0]) : prior_q;
                    reply.data[34] = frame ? tz_resource_debug_bits(&vm, TZ_EDIT_M, state[1]) : prior_m;
                    tz_p16(reply.data + 35, vm.state_size);
                    reply.length = 37;
                    reply.ok = 1;
                } else if (q.index <= vm.state_size) {
                    unsigned offset = q.index - 1;
                    unsigned n = vm.state_size - offset;
                    if (n > sizeof reply.data) n = sizeof reply.data;
                    TzResource view = vm;
                    if (frame) view.state = execution.working;
                    tz_resource_debug_state(&view, offset, reply.data, n);
                    reply.length = (uint16_t)n;
                    reply.ok = 1;
                }
            } else if (mode == TZ_MODE_UCODE && q.inputs == TZ_UCODE_SNAPSHOT &&
                       vm.state_size <= TZ_PAYLOAD - TZ_UCODE_HEADER) {
                memcpy(reply.data, digest, sizeof digest);
                reply.data[32] = tz_resource_debug_bits(&vm, TZ_EDIT_I, inputs);
                reply.data[33] = prior_q;
                reply.data[34] = prior_m;
                tz_resource_debug_state(&vm, 0, reply.data + 35, vm.state_size);
                reply.length = 35 + vm.state_size;
                reply.ok = 1;
            } else
#endif
            reply.ok = module_debug(mode, u, q.inputs, q.index, reply.data, &reply.length);
        }
        if (send(fd, &reply, sizeof reply, MSG_NOSIGNAL) != (ssize_t)sizeof reply) break;
    }
    _exit(0);
done: reply.ok = 0;
    send(fd, &reply, sizeof reply, MSG_NOSIGNAL);
    _exit(1);
}
static void kill_worker(TzHost*h)
{
    if (h->rpc >= 0) close(h->rpc);
    h->rpc = -1;
    if (h->worker > 0) {
        kill(h->worker, SIGKILL);
        while (waitpid(h->worker, NULL, 0) < 0 && errno == EINTR) {
        }
    }
    h->worker = 0;
    h->outputs = 0;
}
static bool receive(TzHost*h, Rpc*r, unsigned timeout)
{
    struct pollfd p = {
        h->rpc, POLLIN, 0
    };
    int result;
    do {
        result = poll(&p, 1, (int)timeout);
    } while (result < 0 && errno == EINTR);
    if (!result) h->rpc_timeouts++;
    if (result <= 0 || recv(h->rpc, r, sizeof *r, 0) != (ssize_t)sizeof *r || !r->ok) {
        kill_worker(h);
        return false;
    }
    return true;
}
static bool rpc(TzHost*h, Rpc*r)
{
    if (h->rpc < 0 || send(h->rpc, r, sizeof *r, MSG_NOSIGNAL) != (ssize_t)sizeof *r) {
        kill_worker(h);
        return false;
    }
    return receive(h, r, h->watchdog_ms);
}
#ifdef TIZI_WITH_UCODE
bool tz_capture_state(TzHost *h, TzPackage *old)
{
    uint8_t digest[32], info[264];
    uint16_t len = 0;
    if (!SHA256(old->image, old->length, digest) ||
        !tz_host_engine(h).debug(h, 0x20, 0, info, &len) || len != 36 || memcmp(info+4, digest, 32) ||
        tz_resource_load(&old->vm, old->image, old->length, 4, 4, old->state, sizeof old->state) != TZ_RES_OK)
        return false;
    for (unsigned offset = 0; offset < old->vm.state_size;) {
        Rpc request = {.op=4, .index=offset};
        if (!rpc(h, &request) || !request.length || request.length > sizeof request.data ||
            offset + request.length > old->vm.state_size) return false;
        memcpy(old->state+offset, request.data, request.length);
        offset += request.length;
    }
    return true;
}
#endif
static uint8_t supported_modes(void)
{
    uint8_t modes = 1;
#ifdef TIZI_WITH_UCODE
    modes |= TZ_MODE_UCODE;
#endif
#ifdef TIZI_WITH_XCODE
    modes |= 2;
#endif
    return modes;
}
static void rewind_inputs(TzHost*h)
{
    h->input_index = 0;
    memset(h->io.output, 0, sizeof h->io.output);
    if (h->input_count) h->inputs = h->input_sequence[0];
}
bool tz_host_load(TzHost*h, const char*path, uint8_t mode)
{
    if (mode != 1 && mode != 2 && mode != TZ_MODE_UCODE) return false;
    if (!(supported_modes() & mode)) return false;
    char resolved[PATH_MAX];
    if(!realpath(path,resolved))return false;
    path=resolved;
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) return false;
    pid_t child = fork();
    if (child < 0) {
        close(pair[0]);
        close(pair[1]);
        return false;
    }
    if (!child) {
        close(pair[0]);
        worker(pair[1], path, mode, h->store, h->watchdog_ms, h->migration);
    }
    close(pair[1]);
    TzHost candidate = *h;
    candidate.rpc = pair[0];
    candidate.worker = child;
    Rpc reply;
    if (!receive(&candidate, &reply, 3000)) return false;
    kill_worker(h);
    h->worker = candidate.worker;
    h->restored = reply.index != 0;
    h->migrated = tz_u16(reply.data);
    h->rpc = candidate.rpc;
    h->mode = mode;
    rewind_inputs(h);
    h->period = (uint32_t)reply.ms;
    snprintf(h->loaded, sizeof h->loaded, "%s", path);
    return true;
}
static uint8_t engine_mode(void*ctx)
{
    return ((TzHost*)ctx)->mode;
}
static uint32_t engine_period(void*ctx)
{
    return ((TzHost*)ctx)->period;
}
static bool engine_reset(void*ctx)
{
    TzHost*h = ctx;
    if (h->rpc < 0) {
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s", h->loaded);
        if (!tz_host_load(h, path, h->mode)) return false;
        if (h->mode != TZ_MODE_UCODE) return true;
    }
    Rpc r = {
        0
    };
    r.op = 2;
    if (!rpc(h, &r)) return false;
    rewind_inputs(h);
    return true;
}
static bool engine_scan(void*ctx, uint64_t ms)
{
    TzHost*h = ctx;
    Rpc r = {
        0
    };
    r.op = 1;
    r.ms = ms;
    // Consume one virtual input per successful scan, then hold the last mask.
    if (h->input_count) h->inputs = h->input_sequence[h->input_index];
    r.inputs = h->inputs;
    if (h->mode == TZ_MODE_UCODE) memcpy(r.words, h->io.input, sizeof r.words);
    if (!rpc(h, &r)) return false;
    if (r.index == TZ_VM_WATCHDOG) h->task_timeouts++;
    if (r.index == TZ_VM_TIMEOUT) h->scan_timeouts++;
    if (r.index) return false;
    h->halt_reason = r.data[0];
    if (h->halt_reason != TZ_HALT_BREAK && h->halt_reason != TZ_HALT_STEP &&
        h->input_index + 1 < h->input_count) ++h->input_index;
    h->outputs = r.outputs;
    memcpy(h->io.output, r.words, sizeof r.words);
    return true;
}
static bool engine_debug(void*ctx, uint8_t op, uint16_t index, uint8_t*b, uint16_t*n)
{
    TzHost*h = ctx;
    Rpc r = {
        0
    };
    if (*n > 264 || h->rpc < 0) return false;
    if (h->mode == TZ_MODE_UCODE && op == 0x28) {
        *b = h->halt_reason;
        *n = 1;
        return *b != TZ_HALT_NONE;
    }
    r.op = 3;
    r.inputs = op;
    r.index = index;
    r.length = *n;
    memcpy(r.data, b, *n);
    /* A rejected debug operation is not an execution fault and must not kill the engine. */
    if (send(h->rpc, &r, sizeof r, MSG_NOSIGNAL) != (ssize_t)sizeof r) {
        kill_worker(h);
        return false;
    }
    struct pollfd p = {
        h->rpc, POLLIN, 0
    };
    int ready;
    do {
        ready = poll(&p, 1, (int)h->watchdog_ms);
    } while (ready < 0 && errno == EINTR);
    if (ready <= 0 || recv(h->rpc, &r, sizeof r, 0) != (ssize_t)sizeof r || r.length > 264) {
        kill_worker(h);
        return false;
    }
    if (!r.ok) return false;
    *n = r.length;
    memcpy(b, r.data, *n);
    return true;
}
static bool engine_healthy(void*ctx)
{
    TzHost*h = ctx;
    return !h->mode || h->rpc >= 0;
}
TzEngine tz_host_engine(TzHost*h)
{
    TzEngine e = {
        h, engine_mode, engine_period, engine_reset, engine_scan, engine_debug, engine_healthy
    };
    return e;
}
static void off(void*ctx)
{
    TzHost *h = ctx;
    h->outputs = 0;
    memset(h->io.output, 0, sizeof h->io.output);
}
static void read_io(void*ctx, uint8_t*di, uint8_t*dout)
{
    TzHost*h = ctx;
    *di = h->inputs;
    *dout = h->outputs;
}
static void abort_upload(void*ctx)
{
    TzHost*h = ctx;
    if (h->upload >= 0) close(h->upload);
    h->upload = -1;
    if (h->staging[0]) unlink(h->staging);
    h->staging[0] = 0;
}
static bool begin_upload(void*ctx, uint8_t mode, uint32_t size)
{
    TzHost*h = ctx;
    abort_upload(h);
    snprintf(h->staging, sizeof h->staging, "%s/upload-XXXXXX", h->store);
    h->upload = mkstemp(h->staging);
    h->upload_mode = mode;
    h->upload_size = size;
    return h->upload >= 0;
}
static bool write_upload(void*ctx, uint32_t offset, const uint8_t*b, uint16_t n)
{
    TzHost*h = ctx;
    return h->upload >= 0 && pwrite(h->upload, b, n, offset) == n;
}
bool tz_publish(TzHost *, const char *, uint8_t, bool, struct TzPackage *);
static bool commit_upload(void*ctx, uint32_t expected)
{
    TzHost*h = ctx;
    if (h->upload < 0 || fsync(h->upload)) return false;
    uint8_t b[4096];
    uint32_t crc = ~0u, total = 0;
    ssize_t n;
    lseek(h->upload, 0, SEEK_SET);
    while ((n = read(h->upload, b, sizeof b)) > 0) {
        crc = tz_crc_update(crc, b, (size_t)n);
        total += (uint32_t)n;
    }
    if (n < 0 || total != h->upload_size || ~crc != expected) return false;
    if (!tz_publish(h, h->staging, h->upload_mode, false, NULL)) return false;
    close(h->upload);
    h->upload = -1;
    h->staging[0] = 0;
    return true;
}
bool tz_publish(TzHost*h, const char *path, uint8_t mode, bool rollback, struct TzPackage *old)
{
    TzHost candidate = *h;
    candidate.worker = 0;
    candidate.rpc = -1;
    candidate.mode = 0;
    candidate.migration = old;
    if (!tz_host_load(&candidate, path, mode)) return false;
    char target[PATH_MAX], previous[PATH_MAX], linkpath[PATH_MAX];
    snprintf(target, sizeof target, "%s/program.bin", h->store);
    snprintf(previous, sizeof previous, "%s/previous.bin", h->store);
    snprintf(linkpath, sizeof linkpath, "%s/previous.new", h->store);
    /* Keep program.bin valid throughout publication. Rollback exchanges
     * the directory entries in a single operation, retaining the newer slot. */
    bool ok = true;
    if (rollback) {
        ok = !renameat2(AT_FDCWD, path, AT_FDCWD, target, RENAME_EXCHANGE);
    } else {
        if (h->mode == TZ_MODE_UCODE && !strcmp(h->loaded, target)) {
            unlink(linkpath);
            ok = !link(target, linkpath) && !rename(linkpath, previous);
            unlink(linkpath);
        }
        if (ok) ok = !rename(path, target);
    }
    if (!ok) {
        kill_worker(&candidate);
        return false;
    }
    int dir = open(h->store, O_RDONLY | O_DIRECTORY);
    if (dir >= 0) {
        fsync(dir);
        close(dir);
    }
    uint8_t last_outputs = h->outputs;
    kill_worker(h);
    h->read_size = 0;
    h->migrated = candidate.migrated;
    h->restored = candidate.restored;
    h->halt_reason = 0;
    h->worker = candidate.worker;
    h->rpc = candidate.rpc;
    h->mode = candidate.mode;
#ifdef TIZI_WITH_UCODE
    /* Only the committed image can invalidate the previous layout. */
    if (!candidate.restored && !tz_retain_clear(h->store))
        fprintf(stderr, "Cannot remove previous UCODE RETAIN record\n");
#endif
    if (old) h->outputs = last_outputs;
    else rewind_inputs(h);
    h->period = candidate.period;
    snprintf(h->loaded, sizeof h->loaded, "%s", target);
    return true;
}
void tz_host_init(TzHost*h, const char*store, unsigned watchdog_ms)
{
    memset(h, 0, sizeof *h);
    h->rpc = h->upload = -1;
    h->period = 10;
    h->watchdog_ms = watchdog_ms;
    char resolved[PATH_MAX];
    if (realpath(store, resolved) && strlen(resolved) < sizeof h->store) store = resolved;
    if (strlen(store) >= sizeof h->store) abort();
    memcpy(h->store, store, strlen(store) + 1);
}
void tz_host_close(TzHost*h)
{
    abort_upload(h);
    kill_worker(h);
}
TzPlatform tz_host_platform(TzHost*h, const char*token, bool stop_on_disconnect)
{
    TzPlatform p = {
        0
    };
    p.context = h;
    p.now_us = tz_host_now;
    p.outputs_off = off;
    p.read_io = read_io;
    p.download_begin = begin_upload;
    p.download_write = write_upload;
    p.download_commit = commit_upload;
    p.download_abort = abort_upload;
    p.modes = supported_modes();
    p.native_format=1;
    p.di_count = p.do_count = 4;
    p.image_limit = 1048576;
#ifdef TIZI_WITH_UCODE
    p.ucode.service = tz_deployment;
    p.ucode.record_fault = tz_log_fault;
    p.ucode.max_version = tz_resource_instruction_version();
    p.ucode.firmware = tz_firmware_default();
    p.ucode.image_bytes = TZ_RESOURCE_MAX_IMAGE;
    p.ucode.state_bytes = TZ_RESOURCE_MAX_STATE;
#endif
    p.stop_on_disconnect = stop_on_disconnect;
    p.access_token = token;
    return p;
}
