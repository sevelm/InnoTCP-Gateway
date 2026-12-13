#pragma once

#include <stdint.h>
#include <stddef.h>

namespace Modbus {

// The unit and PDU are common to both transports. MBAP and CRC stay on the wire.
constexpr size_t maxBody = 254;
constexpr size_t maxTcp = maxBody + 6;
constexpr size_t maxRtu = maxBody + 2;
struct Frame {
    uint16_t tx = 0;
    uint16_t size = 0;
    uint8_t bytes[maxBody]{};
    uint8_t unit() const { return bytes[0]; }
    uint8_t function() const { return bytes[1]; }
};

struct Settings {
    uint32_t baud = 19200;
    uint32_t targetIp = 0; // Network byte order
    uint16_t port = 502;
    uint16_t targetPort = 502;
    uint16_t timeout = 200;
    uint8_t localUnit = 1;
    uint8_t targetUnit = 1;
    uint8_t delay = 1;
    uint8_t stop = 0; // Automatic: transmit two, receive one
    char parity = 'N';
    uint8_t inverse = 0;
    uint8_t exceptions = 1;
    uint8_t enabled = 1;
};

bool valid(const Settings &settings);
uint32_t gapUs(const Settings &settings);
uint16_t word(const uint8_t *bytes);
void putWord(uint8_t *bytes, uint16_t value);
uint16_t crc16(const uint8_t *bytes, size_t count);
size_t encodeTcp(const Frame &frame, uint8_t *out);
size_t encodeRtu(const Frame &frame, uint8_t *out);
bool decodeRtu(const uint8_t *data, size_t count, Frame &result);

// Read exactly needed() bytes or fewer. Pipelined ADUs stay in the socket.
struct TcpReader {
    uint8_t data[maxTcp];
    size_t used = 0;
    size_t needed() const;
    enum State { Incomplete, Invalid, Complete };
    State consume(size_t count, Frame &frame);
};

uint8_t requestError(const Frame &request);
bool matches(const Frame &request, const Frame &response);
Frame exception(const Frame &request, uint8_t code);
bool mapRequest(const Settings &settings, const Frame &input, uint16_t tx, Frame &output);
bool mapReply(const Frame &original, const Frame &request, Frame &response);
bool makeRequest(Frame &out, uint8_t unit, uint8_t function, uint16_t address,
                 uint16_t count, const char *values = "");

} // namespace Modbus
