#ifndef PROTOCOL_H
#define PROTOCOL_H
#include <stdint.h>
#define PROTOCOL_MAX_PAYLOAD 59U
#define PROTOCOL_MAX_FRAME (PROTOCOL_MAX_PAYLOAD + 11U)
#define PROTOCOL_VERSION 1U
enum { CMD_STATUS = 1, CMD_STATS, CMD_LIST, CMD_READ, CMD_DEBUG, CMD_HEALTH, CMD_STREAM, CMD_STREAM_INFO, CMD_VERIFY, CMD_USER_STATUS, CMD_RECORD, CMD_TEST_EVENT };
enum { REPLY_OK, REPLY_INVALID, REPLY_BUSY, REPLY_MISSING, REPLY_IO, REPLY_CORRUPT, REPLY_UNSAFE };

enum { RECORD_NONE, RECORD_CAPTURING, RECORD_PENDING, RECORD_WRITING,
       RECORD_SAVED, RECORD_FAILED, RECORD_DISABLED, RECORD_UNAVAILABLE, RECORD_DROPPED };
enum { SENSOR_STARTING, SENSOR_RUNNING, SENSOR_FAULT };

#define STREAM_FRAME 0x40U
#define STREAM_PAYLOAD_BYTES 36U
#define STREAM_ALARM 1U
#define STREAM_TRIGGER 2U
#define STREAM_SYNTHETIC 4U

typedef struct {
    uint8_t command, id, length;
    uint8_t payload[PROTOCOL_MAX_PAYLOAD];
} Message;

typedef struct {
    uint8_t bytes[PROTOCOL_MAX_FRAME];
    uint8_t used;
    uint32_t last_byte;
} FrameParser;

uint16_t Wire_Get16(const uint8_t *bytes);
uint32_t Wire_Get32(const uint8_t *bytes);
void Wire_Put16(uint8_t *bytes, uint16_t value);
void Wire_Put32(uint8_t *bytes, uint32_t value);
uint32_t CRC32_Update(uint32_t crc, const void *data, uint32_t length);
unsigned Protocol_Encode(const Message *message, uint8_t *bytes);
int Protocol_Feed(FrameParser *parser, uint8_t byte, uint32_t now, Message *message);
#endif
