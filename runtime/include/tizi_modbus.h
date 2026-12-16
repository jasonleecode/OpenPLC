#ifndef TIZI_MODBUS_H
#define TIZI_MODBUS_H
#include "tizi_resource.h"

/* Server process image. Writes are confined to the virtual inputs. */
typedef struct {
    uint8_t *coils;
    uint8_t discrete;
    TzDeviceIO *words;
    bool writable;
} TzModbusMap;

uint16_t tz_modbus_crc(const uint8_t *data, size_t size);
/* PDU only. Caller supplies a 253-byte output buffer. */
size_t tz_modbus_pdu(TzModbusMap map, const uint8_t *request, size_t size, uint8_t *reply);
#endif
