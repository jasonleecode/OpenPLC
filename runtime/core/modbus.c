#include "tizi_modbus.h"
#include <string.h>

uint16_t tz_modbus_crc(const uint8_t *data, size_t size)
{
    uint16_t crc = 0xffff;
    while (size--) {
        crc ^= *data++;
        for (unsigned i = 0; i < 8; ++i)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xa001 : 0);
    }
    return crc;
}

static uint16_t word(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static size_t error(uint8_t *reply, unsigned code)
{
    reply[0] |= 0x80;
    reply[1] = (uint8_t)code;
    return 2;
}

size_t tz_modbus_pdu(TzModbusMap map, const uint8_t *p, size_t n, uint8_t *reply)
{
    if (!n || n > 253) return 0;
    unsigned fc = reply[0] = p[0];
    bool bits = fc == 1 || fc == 2 || fc == 5 || fc == 15;
    bool single = fc == 5 || fc == 6;
    bool multi = fc == 15 || fc == 16;
    if (!(fc >= 1 && fc <= 4) && !(map.writable && (single || multi))) return error(reply, 1);
    if (multi ? n < 6 : n != 5) return error(reply, 3);
    unsigned start = word(p+1), value = word(p+3), count = single ? 1 : value;
    unsigned limit = bits ? (multi ? 1968 : 2000) : (multi ? 123 : 125);
    if (!count || count > limit) return error(reply, 3);
    unsigned bytes = bits ? (count+7)/8 : count*2;
    if (multi && (p[5] != bytes || n != 6 + bytes)) return error(reply, 3);
    if (fc == 5 && value != 0 && value != 0xff00) return error(reply, 3);
    if (start + count > (bits ? 4u : TZ_IO_WORDS)) return error(reply, 2);

    if (single || multi) {
        /* Validate the whole request before changing a single value. */
        for (unsigned i = 0; i < count; ++i) {
            if (bits) {
                uint8_t mask = (uint8_t)(1u << (start+i));
                bool on = single ? value != 0 : (p[6] & (1u << i)) != 0;
                if (on) *map.coils |= mask;
                else *map.coils &= (uint8_t)~mask;
            } else map.words->input[start+i] = single ? value : word(p+6+2*i);
        }
        memcpy(reply, p, 5);
        return 5;
    }
    reply[1] = (uint8_t)bytes;
    if (bits) {
        reply[2] = ((fc == 1 ? *map.coils : map.discrete) >> start) & ((1u << count)-1);
    } else {
        const uint16_t *source = fc == 3 ? map.words->input : map.words->output;
        for (unsigned i = 0; i < count; ++i) {
            uint16_t v = source[start+i];
            reply[2+2*i] = v >> 8;
            reply[3+2*i] = (uint8_t)v;
        }
    }
    return 2 + bytes;
}
