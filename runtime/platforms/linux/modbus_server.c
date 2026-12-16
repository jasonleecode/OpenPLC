#define _GNU_SOURCE
#include "modbus_server.h"
#include "host.h"
#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>

static void drop(TzModbusPeer *p)
{
    if (p->fd >= 0) close(p->fd);
    *p = (TzModbusPeer){.fd = -1};
}

void tz_modbus_close(TzModbusServer *s)
{
    if (s->listener >= 0) close(s->listener);
    drop(&s->rtu);
    for (unsigned i = 0; i < 4; ++i) drop(s->clients+i);
}

bool tz_modbus_start(TzModbusServer *s, int port, int serial, unsigned baud, unsigned unit)
{
    *s = (TzModbusServer){.listener = -1, .unit = unit, .rtu.fd = serial};
    for (unsigned i = 0; i < 4; ++i) s->clients[i].fd = -1;
    if (serial >= 0) {
        s->gap_us = baud > 19200 ? 1750 : (38500000u+baud-1)/baud;
        s->inter_us = baud > 19200 ? 750 : (16500000u+baud-1)/baud;
    }
    if (port < 0) return true;
    int fd = socket(AF_INET, SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    s->listener = fd;
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(port),
                               .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof addr;
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    if (bind(fd, (struct sockaddr*)&addr, len) || listen(fd, 4) ||
        getsockname(fd, (struct sockaddr*)&addr, &len)) return false;
    fprintf(stderr, "Modbus TCP 127.0.0.1:%u unit=%u\n", ntohs(addr.sin_port), unit);
    return true;
}

static bool again(void)
{
    return errno == EAGAIN || errno == EINTR;
}

static void flush(TzModbusPeer *p)
{
    if (!p->pending) return;
    ssize_t n = write(p->fd, p->tx+p->sent, p->pending-p->sent);
    if (n < 0) {
        if (!again()) drop(p);
        return;
    }
    p->sent += (size_t)n;
    if (p->sent == p->pending) p->sent = p->pending = 0;
}

/* Consume one ADU per client per turn. Leave coalesced requests in the socket. */
static void tcp(TzModbusPeer *p, unsigned unit, TzModbusMap map, uint64_t now)
{
    if (now - p->last > 30000000) return drop(p);
    if (p->pending) return flush(p);
    for (int part = 0; part < 2; ++part) {
        size_t end = 6;
        if (p->used >= 6) {
            unsigned len = p->rx[4]*256u + p->rx[5];
            if (p->rx[2] || p->rx[3] || len < 2 || len > 254) return drop(p);
            end += len;
        }
        ssize_t n = read(p->fd, p->rx+p->used, end-p->used);
        if (n < 0 && again()) return;
        if (n <= 0) return drop(p);
        p->last = now;
        p->used += (size_t)n;
        if (p->used < end) return;
        if (end == 6) continue;
        p->used = 0;
        if (p->rx[6] != unit) return;
        memcpy(p->tx, p->rx, 7);
        size_t size = tz_modbus_pdu(map, p->rx+7, end-7, p->tx+7);
        p->tx[5] = (uint8_t)(size+1);
        p->pending = size+7;
        return flush(p);
    }
}

static void rtu(TzModbusServer *s, TzModbusMap map, uint64_t now)
{
    TzModbusPeer *p = &s->rtu;
    if (p->pending) return flush(p);
    uint64_t idle = now-p->last;
    if (p->used && idle >= s->gap_us) {
        size_t n = p->used;
        p->used = 0;
        bool valid = !p->discard && n >= 4 && n <= 256 && !tz_modbus_crc(p->rx,n);
        p->discard = false;
        if (!valid || (p->rx[0] && p->rx[0] != s->unit)) return;
        if (!p->rx[0] && p->rx[1] <= 4) return;
        size_t size = tz_modbus_pdu(map, p->rx+1, n-3, p->tx+1);
        if (!p->rx[0]) return;
        p->tx[0] = p->rx[0];
        uint16_t crc = tz_modbus_crc(p->tx,size+1);
        p->tx[size+1] = (uint8_t)crc;
        p->tx[size+2] = crc >> 8;
        p->pending = size+3;
        return flush(p);
    }
    uint8_t data[256];
    ssize_t n = read(p->fd, data, sizeof data);
    if (n < 0 && !again()) return drop(p);
    if (n <= 0) return;
    if (p->used && idle > s->inter_us) p->discard = true;
    p->last = now;
    if ((size_t)n > sizeof p->rx - p->used) p->discard = true;
    else {
        memcpy(p->rx+p->used, data, (size_t)n);
        p->used += (size_t)n;
    }
}

void tz_modbus_service(TzModbusServer *s, TzModbusMap map)
{
    uint64_t now = tz_host_now(NULL);
    if (s->rtu.fd >= 0) rtu(s, map, now);
    if (s->listener < 0) return;
    int fd = accept4(s->listener, NULL, NULL, SOCK_NONBLOCK|SOCK_CLOEXEC);
    for (unsigned i = 0; i < 4; ++i) {
        TzModbusPeer *p = &s->clients[i];
        if (p->fd < 0 && fd >= 0) {
            p->fd = fd;
            p->last = now;
            fd = -1;
        }
        if (p->fd >= 0) tcp(p,s->unit,map,now);
    }
    if (fd >= 0) close(fd);
}
