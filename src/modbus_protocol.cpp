#include "modbus_protocol.hpp"

#include <string.h>

namespace Modbus {

bool valid(const Settings &s) {
    switch (s.baud) {
        case 300: case 600: case 1200: case 2400: case 4800: case 9600:
        case 14400: case 19200: case 38400: case 57600: case 115200: case 230400: break;
        default: return false;
    }
    const uint8_t first = reinterpret_cast<const uint8_t *>(&s.targetIp)[0];
    const bool targetValid = first != 0 && first != 127 && first < 224;
    return s.port && s.port != 80 && s.targetPort && s.targetPort != 80 &&
           (s.targetIp ? targetValid : !s.inverse) &&
           s.timeout >= 1 && s.timeout <= 60000 &&
           s.localUnit && s.localUnit <= 254 && s.delay <= 254 && s.stop <= 2 &&
           (s.parity == 'N' || s.parity == 'E' || s.parity == 'O') &&
           s.inverse <= 1 && s.exceptions <= 1 && s.enabled <= 1;
}

uint32_t gapUs(const Settings &s) {
    const uint32_t bits = 9 + (s.parity != 'N') + (s.stop == 1 ? 1 : 2);
    uint32_t gap = (bits * 3500000UL + s.baud - 1) / s.baud;
    if (s.delay == 1 && gap < 2000) gap = 2000;
    if (s.delay > 1) gap += s.delay * 1000UL;
    return gap;
}

uint16_t word(const uint8_t *p) {
    return (uint16_t(p[0]) << 8) | p[1];
}

void putWord(uint8_t *p, uint16_t value) {
    p[0] = value >> 8;
    p[1] = value;
}

uint16_t crc16(const uint8_t *p, size_t count) {
    uint16_t crc = 0xffff;
    while (count--) {
        crc ^= *p++;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1) ? 0xa001 : 0);
        }
    }
    return crc;
}

size_t encodeTcp(const Frame &f, uint8_t *out) {
    if (f.size < 2 || f.size > maxBody) return 0;
    putWord(out, f.tx);
    putWord(out + 2, 0);
    putWord(out + 4, f.size);
    memcpy(out + 6, f.bytes, f.size);
    return f.size + 6;
}

size_t encodeRtu(const Frame &f, uint8_t *out) {
    if (f.size < 2 || f.size > maxBody) return 0;
    memcpy(out, f.bytes, f.size);
    const uint16_t crc = crc16(out, f.size);
    out[f.size] = crc;
    out[f.size + 1] = crc >> 8;
    return f.size + 2;
}

bool decodeRtu(const uint8_t *data, size_t count, Frame &result) {
    if (count < 4 || count > maxRtu || crc16(data, count) != 0) return false;
    result.size = count - 2;
    result.tx = 0;
    memcpy(result.bytes, data, result.size);
    return true;
}

size_t TcpReader::needed() const {
    return used < 6 ? 6 - used : 6 + word(data + 4) - used;
}

TcpReader::State TcpReader::consume(size_t count, Frame &f) {
    if (count > needed()) return Invalid;
    used += count;
    if (used < 6) return Incomplete;
    const uint16_t size = word(data + 4);
    if (word(data + 2) != 0 || size < 2 || size > maxBody) return Invalid;
    if (needed()) return Incomplete;
    f.size = size;
    f.tx = word(data);
    memcpy(f.bytes, data + 6, size);
    used = 0;
    return Complete;
}

// Validate standard reads and writes before putting them on the bus. Other
// functions, including vendor-specific PDUs, are transported transparently.
uint8_t requestError(const Frame &q) {
    if (q.size < 2 || q.size > maxBody || !q.function() || q.function() >= 128) return 1;
    const uint8_t fc = q.function();
    if (fc > 6 && fc != 15 && fc != 16) return 0;
    if (q.size < 6 || (fc <= 6 && q.size != 6)) return 3;
    uint16_t count = word(q.bytes + 4);
    if (fc == 5 && count != 0 && count != 0xff00) return 3;
    if (fc == 5 || fc == 6) return 0;
    const uint16_t limit = fc <= 2 ? 2000 : fc <= 4 ? 125 : fc == 15 ? 1968 : 123;
    if (!count || count > limit) return 3;
    if (word(q.bytes + 2) + uint32_t(count) > 65536) return 2;
    if (fc > 6) {
        const uint16_t bytes = fc == 15 ? (count + 7) / 8 : count * 2;
        if (q.size != bytes + 7 || q.bytes[6] != bytes) return 3;
    }
    return 0;
}

bool matches(const Frame &q, const Frame &a) {
    if (a.size < 2 || a.size > maxBody || q.unit() != a.unit()) return false;
    if (a.function() == (q.function() | 0x80)) return a.size == 3 && a.bytes[2];
    if (a.function() != q.function()) return false;
    switch (q.function()) {
        case 1: case 2: case 3: case 4: {
            const unsigned count = word(q.bytes + 4);
            const unsigned bytes = q.function() <= 2 ? (count + 7) / 8 : count * 2;
            return a.size == bytes + 3 && a.bytes[2] == bytes;
        }
        case 5: case 6: case 15: case 16:
            return a.size == 6 && memcmp(q.bytes, a.bytes, 6) == 0;
        case 22:
            return q.size == 8 && a.size == 8 && memcmp(q.bytes, a.bytes, 8) == 0;
        default: return true;
    }
}

Frame exception(const Frame &q, uint8_t code) {
    Frame a;
    a.size = 3;
    a.tx = q.tx;
    a.bytes[0] = q.unit();
    a.bytes[1] = q.function() | 0x80;
    a.bytes[2] = code;
    return a;
}

bool mapRequest(const Settings &s, const Frame &input, uint16_t tx, Frame &output) {
    if (input.unit() != s.localUnit) return false;
    output = input;
    output.tx = tx;
    output.bytes[0] = s.targetUnit;
    return true;
}

bool mapReply(const Frame &original, const Frame &request, Frame &response) {
    if (response.tx != request.tx || !matches(request, response)) return false;
    response.bytes[0] = original.unit();
    response.tx = original.tx;
    return true;
}

static bool nextValue(const char *&p, uint16_t &out, bool last) {
    while (*p == ' ') ++p;
    if (*p < '0' || *p > '9') return false;
    uint32_t value = 0;
    while (*p >= '0' && *p <= '9') {
        value = value * 10 + (*p++ - '0');
        if (value > 65535) return false;
    }
    while (*p == ' ') ++p;
    out = value;
    if (last) return !*p;
    return *p++ == ',';
}

bool makeRequest(Frame &q, uint8_t unit, uint8_t fc, uint16_t address,
                 uint16_t count, const char *values) {
    if (!unit || unit > 254 || !fc || (fc > 6 && fc != 15 && fc != 16)) return false;
    q = Frame{};
    q.size = 6;
    q.bytes[0] = unit;
    q.bytes[1] = fc;
    putWord(q.bytes + 2, address);
    putWord(q.bytes + 4, count);
    if (fc <= 4) return !requestError(q);
    if (!count || ((fc == 5 || fc == 6) && count != 1)) return false;
    if (fc == 15 || fc == 16) {
        if (count > (fc == 15 ? 1968 : 123)) return false;
        q.bytes[6] = fc == 15 ? (count + 7) / 8 : count * 2;
        q.size = 7 + q.bytes[6];
    }
    for (unsigned i = 0; i < count; ++i) {
        uint16_t value;
        if (!nextValue(values, value, i + 1 == count)) return false;
        if ((fc == 5 || fc == 15) && value > 1) return false;
        if (fc == 15) q.bytes[7 + i / 8] |= value << (i % 8);
        else if (fc == 16) putWord(q.bytes + 7 + 2 * i, value);
        else putWord(q.bytes + 4, fc == 5 && value ? 0xff00 : value);
    }
    return !requestError(q);
}

} // namespace Modbus
