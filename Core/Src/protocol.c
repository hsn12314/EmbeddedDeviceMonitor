#include "protocol.h"
#include <string.h>

uint16_t Wire_Get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

uint32_t Wire_Get32(const uint8_t *p)
{
    return Wire_Get16(p) | ((uint32_t)Wire_Get16(p + 2) << 16);
}

void Wire_Put16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

void Wire_Put32(uint8_t *p, uint32_t value)
{
    Wire_Put16(p, (uint16_t)value);
    Wire_Put16(p + 2, (uint16_t)(value >> 16));
}

uint32_t CRC32_Update(uint32_t crc, const void *data, uint32_t length)
{
    const uint8_t *bytes = data;
    unsigned i;
    while (length--) {
        crc ^= *bytes++;
        for (i = 0; i < 8; ++i)
            crc = (crc >> 1) ^ ((crc & 1U) ? 0xEDB88320UL : 0U);
    }
    return crc;
}

unsigned Protocol_Encode(const Message *message, uint8_t *bytes)
{
    unsigned length = message->length;
    if (length > PROTOCOL_MAX_PAYLOAD) return 0;
    bytes[0] = 0xA5;
    bytes[1] = 0x5A;
    bytes[2] = PROTOCOL_VERSION;
    bytes[3] = message->command;
    bytes[4] = message->id;
    Wire_Put16(bytes + 5, (uint16_t)length);
    memcpy(bytes + 7, message->payload, length);
    Wire_Put32(bytes + 7 + length, ~CRC32_Update(0xFFFFFFFFUL, bytes + 2, 5 + length));
    return 11 + length;
}

/* Returns 1 for a frame, -1 for a discarded frame, and 0 while collecting. */
int Protocol_Feed(FrameParser *parser, uint8_t byte, uint32_t now, Message *message)
{
    uint16_t length;
    if (now - parser->last_byte > 100U) parser->used = 0;
    parser->last_byte = now;
    if (parser->used == 0 && byte != 0xA5U) return 0;
    if (parser->used == 1 && byte != 0x5AU) {
        parser->used = byte == 0xA5U ? 1 : 0;
        return 0;
    }
    parser->bytes[parser->used++] = byte;
    if (parser->used < 7) return 0;
    length = Wire_Get16(parser->bytes + 5);
    if (length <= PROTOCOL_MAX_PAYLOAD && parser->bytes[2] == PROTOCOL_VERSION) {
        if (parser->used < 11U + length) return 0;
        parser->used = 0;
        if (Wire_Get32(parser->bytes + 7 + length) ==
            ~CRC32_Update(0xFFFFFFFFUL, parser->bytes + 2, 5U + length)) {
            message->command = parser->bytes[3];
            message->id = parser->bytes[4];
            message->length = (uint8_t)length;
            memcpy(message->payload, parser->bytes + 7, length);
            return 1;
        }
        return -1;
    }
    parser->used = 0;
    return -1;
}
