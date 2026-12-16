#define _GNU_SOURCE
#include "host.h"
#include "tizi_metrics.h"
#include <inttypes.h>
#include "modbus_server.h"
#include "tizi_resource.h"
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <termios.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
static volatile sig_atomic_t closing;
static void quit(int sig)
{
    (void)sig;
    closing = 1;
}
typedef struct {
    int fd;
    uint32_t channel;
    bool serial;
    TzParser parser;
    uint8_t tx[TZ_ENCODED_MAX * 2];
    size_t sent, queued;
} Connection;
static int serial_open(const char*path, unsigned baud, bool rtu)
{
    speed_t speed = baud == 9600 ? B9600 : baud == 19200 ? B19200 : baud == 38400 ? B38400 : baud ==
                    57600 ? B57600 : baud == 115200 ? B115200 : 0;
    if (!speed) {
        errno = EINVAL;
        return -1;
    }
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    if (flock(fd, LOCK_EX | LOCK_NB)) {
        close(fd);
        return -1;
    }
    struct termios t;
    if (tcgetattr(fd, &t)) {
        close(fd);
        return -1;
    }
    cfmakeraw(&t);
    t.c_cflag |= CLOCAL | CREAD;
    if (rtu) t.c_cflag |= CSTOPB;
    else t.c_cflag &= ~CSTOPB;
    t.c_cflag &= ~CRTSCTS;
    cfsetispeed(&t, speed);
    cfsetospeed(&t, speed);
    if (tcsetattr(fd, TCSANOW, &t)) {
        close(fd);
        return -1;
    }
    tcflush(fd, TCIOFLUSH);
    return fd;
}
static void disconnect_client(TzRuntime*r, Connection*c)
{
    tz_runtime_disconnect(r, c->channel);
    close(c->fd);
    memset(c, 0, sizeof *c);
    c->fd = -1;
}
int main(int argc, char**argv)
{
    const char*bind_address = "127.0.0.1", *serial = NULL, *store = "./tizi-state", *image = NULL, *token = getenv(
        "TIZI_ACCESS_TOKEN");
    unsigned port = 6699, baud = 115200, watchdog = 200;
    unsigned mb_unit = 1, mb_baud = 19200;
    int mb_port = -1;
    const char *mb_serial = NULL;
    bool mb_write = false;
    bool metrics = false;
    TzMetrics timing = {0};
    bool autostart = false, stop_disconnect = true;
    uint8_t mode = 0, inputs[256] = {0};
    size_t input_count = 0;
    for (int i = 1; i < argc; i++) {
        const char *arg=argv[i];
        if(!strcmp(arg,"--modbus-write")){mb_write=true;continue;}
        if(!strcmp(arg,"--metrics")){metrics=true;continue;}
        if(!strcmp(arg,"--autostart")){autostart=true;continue;}
        if(!strcmp(arg,"--continue-on-disconnect")){stop_disconnect=false;continue;}
        if(!strcmp(arg,"--help")){puts("tizi-runtime [--bind IPv4 --port N] [--serial PATH --baud 115200] [--store DIR] [--image FILE --mode UCODE|NCC|XCODE] [--watchdog-ms 200] [--inputs BITMASK[,BITMASK...]] [--metrics] [--autostart] [--continue-on-disconnect] [--modbus-port N] [--modbus-rtu PATH --modbus-baud 19200] [--modbus-unit 1] [--modbus-write]");return 0;}
        if(i+1>=argc){fprintf(stderr,"Missing value for %s\n",arg);return 2;}
        const char *value=argv[++i];
        if(!strcmp(arg,"--bind"))bind_address=value;
        else if(!strcmp(arg,"--serial"))serial=value;
        else if(!strcmp(arg,"--modbus-rtu"))mb_serial=value;
        else if(!strcmp(arg,"--store"))store=value;
        else if(!strcmp(arg,"--image"))image=value;
        else if (!strcmp(arg, "--inputs")) {
            input_count = 0;
            for (;;) {
                char *end;
                errno = 0;
                unsigned long mask = strtoul(value, &end, 0);
                if (errno || end == value || (*end && *end != ',') || mask >= 16 || input_count >= sizeof inputs) {
                    fprintf(stderr, "Expected 1..256 input masks in the range 0..15\n");
                    return 2;
                }
                inputs[input_count++] = (uint8_t)mask;
                if (!*end) break;
                value = end + 1;
            }
        }
        else if (!strcmp(arg, "--mode")) {
            if (!strcmp(value, "UCODE") || !strcmp(value, "RESOURCE")) mode = TZ_MODE_UCODE;
            else if (!strcmp(value, "NCC")) mode = 1;
            else if (!strcmp(value, "XCODE")) mode = 2;
            else { fprintf(stderr, "Invalid mode\n"); return 2; }
        }
        else {
            char *end;errno=0;unsigned long n=strtoul(value,&end,0);
            if(errno || !*value || *end || n>UINT32_MAX){fprintf(stderr,"Invalid numeric option %s\n",arg);return 2;}
            if(!strcmp(arg,"--modbus-port") && n<=65535)mb_port=(int)n;
            else if(!strcmp(arg,"--modbus-baud"))mb_baud=(unsigned)n;
            else if(!strcmp(arg,"--modbus-unit"))mb_unit=(unsigned)n;
            else if(!strcmp(arg,"--port"))port=(unsigned)n;
            else if(!strcmp(arg,"--baud"))baud=(unsigned)n;
            else if(!strcmp(arg,"--watchdog-ms"))watchdog=(unsigned)n;
            else {fprintf(stderr,"Invalid option %s (see --help)\n",arg);return 2;}
        }
    }
    if (mb_unit < 1 || mb_unit > 247 || (mb_write && (input_count || (mb_port < 0 && !mb_serial)))) {
        fprintf(stderr, "Invalid Modbus unit or conflicting virtual input sources\n");
        return 2;
    }
    if (port > 65535 || !watchdog || watchdog > 2000 || strlen(store) > PATH_MAX - 64 || (image && !mode) ||
        (token && strlen(token) > 128)) {
        fprintf(stderr, "Invalid configuration\n");
        return 2;
    }
    if (strcmp(bind_address, "127.0.0.1") && (!token || !*token)) {
        fprintf(stderr, "Non-loopback binding requires TIZI_ACCESS_TOKEN\n");
        return 2;
    }
    if (mkdir(store, 0700) && errno != EEXIST) {
        perror("store");
        return 1;
    }
    char lockpath[PATH_MAX];
    snprintf(lockpath, sizeof lockpath, "%s/runtime.lock", store);
    int lock = open(lockpath, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) {
        fprintf(stderr, "Store is already in use\n");
        return 1;
    }
    TzHost host;
    tz_host_init(&host, store, watchdog);
    host.inputs = inputs[0];
    host.input_sequence = inputs;
    host.input_count = input_count;
    if (image && !tz_host_load(&host, image, mode)) {
        fprintf(stderr, "Cannot load requested PLC image\n");
        return 1;
    }
    if (!image) {
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s/program.bin", store);
        FILE*f = fopen(path, "rb");
        if (f) {
            uint8_t magic[4];
            size_t n = fread(magic, 1, 4, f);
            fclose(f);
            if (n == 4) {
                uint8_t m = !memcmp(magic, "\177ELF", 4) ? 1 :
                            tz_u32(magic) == 0x57415300 ? 2 :
                            (!memcmp(magic, TZ_RESOURCE_MAGIC, 4) || !memcmp(magic, "TZDP", 4)) ? TZ_MODE_UCODE : 0;
                if (m && !tz_host_load(&host, path, m)) fprintf(stderr, "Stored image rejected; awaiting download\n");
            }
        }
    }
    TzRuntime runtime;
    tz_runtime_init(&runtime, tz_host_engine(&host), tz_host_platform(&host, token,
                                                                      stop_disconnect),
                    (uint32_t)tz_host_now(NULL) ^ (uint32_t)getpid());
    if (autostart && host.mode) {
        runtime.state = TZ_RUNNING;
        runtime.next_us = tz_host_now(NULL) + (uint64_t)runtime.period_ms * 1000;
    }
    int listener = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    struct sockaddr_in addr = {
        0
    };
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    if (listener < 0) {
        perror("socket");
        return 1;
    }
    if (inet_pton(AF_INET, bind_address, &addr.sin_addr) != 1) {
        fprintf(stderr, "Invalid IPv4 bind address\n");
        return 2;
    }
    if (bind(listener, (struct sockaddr*)&addr, sizeof addr) || listen(listener, 8)) {
        perror("listen");
        return 1;
    }
    socklen_t alen = sizeof addr;
    getsockname(listener, (struct sockaddr*)&addr, &alen);
    Connection clients[9];
    memset(clients, 0, sizeof clients);
    for (unsigned i = 0; i < 9; i++) clients[i].fd = -1;
    uint32_t channel = 1;
    if (serial) {
        clients[0].fd = serial_open(serial, baud, false);
        if (clients[0].fd < 0) {
            perror("serial");
            return 1;
        }
        clients[0].serial = true;
        clients[0].channel = channel++;
    }
    TzModbusServer mb;
    int mb_fd = mb_serial ? serial_open(mb_serial, mb_baud, true) : -1;
    if ((mb_serial && mb_fd < 0) || !tz_modbus_start(&mb,mb_port,mb_fd,mb_baud,mb_unit)) {
        perror("Modbus");
        return 1;
    }
    signal(SIGINT, quit);
    signal(SIGTERM, quit);
    signal(SIGPIPE, SIG_IGN);
    printf("TiZi Runtime v2 listening %s:%u modes=%u serial=%s\n", bind_address, ntohs(
               addr.sin_port), runtime.platform.modes, serial ? serial : "none");
    fflush(stdout);
    uint64_t reopen_at = 0;
    while (!closing) {
        if (serial && clients[0].fd < 0 && tz_host_now(NULL) >= reopen_at) {
            clients[0].fd = serial_open(serial, baud, false);
            clients[0].serial = true;
            clients[0].channel = channel++;
            reopen_at = tz_host_now(NULL) + 1000000;
        }
        if (metrics && runtime.state == TZ_RUNNING) {
            uint64_t start = tz_host_now(NULL), due = runtime.next_us;
            uint64_t period = runtime.period_ms * 1000u, tick = runtime.tick;
            tz_runtime_poll(&runtime);
            if (runtime.tick != tick)
                tz_measure(&timing, start, runtime.scan_us, period,
                           start > due ? (start - due) / period : 0, false);
            if (runtime.state != TZ_RUNNING) timing.consecutive = false;
        } else {
            timing.consecutive = false;
            tz_runtime_poll(&runtime);
        }
        if (mb_serial || mb_port >= 0)
            tz_modbus_service(&mb,(TzModbusMap){&host.inputs, host.outputs, &host.io, mb_write});
        struct pollfd fds[10];
        fds[0] = (struct pollfd){
            listener, POLLIN, 0
        };
        for (unsigned i = 0; i < 9; i++) fds[i + 1] = (struct pollfd){
                clients[i].fd, (short)(POLLIN | (clients[i].queued ? POLLOUT : 0)), 0
            };
        struct timespec wait = {0, mb_serial ? 200000 : 1000000};
        if (ppoll(fds, 10, &wait, NULL) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (fds[0].revents & POLLIN) {
            int fd = accept4(listener, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (fd >= 0) {
                unsigned i;
                for (i = 1; i < 9; i++) if (clients[i].fd < 0) {
                        clients[i].fd = fd;
                        clients[i].channel = channel++;
                        break;
                    }
                if (i == 9) close(fd);
            }
        }
        for (unsigned i = 0; i < 9; i++) {
            Connection*c = &clients[i];
            short ev = fds[i + 1].revents;
            if (c->fd < 0) continue;
            if (ev & (POLLERR | POLLHUP | POLLNVAL)) {
                disconnect_client(&runtime, c);
                continue;
            }
            if (ev & POLLIN) {
                uint8_t bytes[512];
                ssize_t n = read(c->fd, bytes, sizeof bytes);
                if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                    disconnect_client(&runtime, c);
                    continue;
                }
                for (ssize_t j = 0; j < n; j++) {
                    TzMessage q, a;
                    if (tz_feed(&c->parser, bytes[j], (uint32_t)(tz_host_now(NULL) / 1000), &q) == 1) {
                        tz_runtime_request(&runtime, c->channel, &q, &a);
                        uint8_t encoded[TZ_ENCODED_MAX];
                        size_t count = tz_encode(&a, encoded);
                        if (c->queued + count > sizeof c->tx) {
                            disconnect_client(&runtime, c);
                            break;
                        }
                        memcpy(c->tx + c->queued, encoded, count);
                        c->queued += count;
                    }
                }
            }
            if (c->fd >= 0 && c->queued) {
                ssize_t n = write(c->fd, c->tx + c->sent, c->queued - c->sent);
                if (n > 0) {
                    c->sent += (size_t)n;
                    if (c->sent == c->queued) c->sent = c->queued = 0;
                }
                else if (n < 0 && errno != EAGAIN && errno != EINTR) disconnect_client(&runtime, c);
            }
        }
    }
    for (unsigned i = 0; i < 9; i++) if (clients[i].fd >= 0) disconnect_client(&runtime, &clients[i]);
    if (metrics)
        fprintf(stderr, "scans=%" PRIu64 " period_us=%" PRIu64 " max_jitter_us=%" PRIu64
                " max_duration_us=%" PRIu64 " missed=%" PRIu64 " task_timeouts=%" PRIu64
                " scan_timeouts=%" PRIu64 " rpc_timeouts=%" PRIu64 "\n",
                timing.scans, timing.period_us, timing.max_jitter_us, timing.max_duration_us,
                timing.missed, host.task_timeouts, host.scan_timeouts, host.rpc_timeouts);
    tz_modbus_close(&mb);
    close(listener);
    tz_host_close(&host);
    close(lock);
    return 0;
}
