#ifndef TIZI_MODBUS_SERVER_H
#define TIZI_MODBUS_SERVER_H
#include "tizi_modbus.h"

typedef struct {
    int fd;
    size_t used, sent, pending;
    uint64_t last;
    uint8_t rx[260], tx[260];
    bool discard;
} TzModbusPeer;
typedef struct {
    int listener;
    unsigned unit, gap_us, inter_us;
    TzModbusPeer rtu, clients[4];
} TzModbusServer;

bool tz_modbus_start(TzModbusServer *s, int port, int serial, unsigned baud, unsigned unit);
void tz_modbus_service(TzModbusServer *s, TzModbusMap map);
void tz_modbus_close(TzModbusServer *s);
#endif
