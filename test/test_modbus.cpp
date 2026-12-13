#include "modbus_transport.hpp"

#include <assert.h>
#include <stdio.h>
#include <initializer_list>
#include <string.h>

using namespace Modbus;

static Outcome simulated = Outcome::Success;
static bool wrongTx = false;
static unsigned sends = 0;

// The only transports linked into this host test. No physical writes.
static Outcome answer(const Frame &q, Frame &a) {
    ++sends;
    if (simulated == Outcome::Exception) {
        a = exception(q, 2);
        return Outcome::Success;
    }
    if (simulated != Outcome::Success) return simulated;
    a = q;
    if (q.function() == 4) {
        a.size = 7;
        a.bytes[2] = 4;
        putWord(a.bytes + 3, 0x4366);
        putWord(a.bytes + 5, 0);
    }
    if (q.function() == 15 || q.function() == 16) a.size = 6;
    assert(matches(q, a));
    return Outcome::Success;
}

Outcome Modbus::exchangeSerial(const Frame &q, Frame &a) {
    uint8_t bytes[maxRtu];
    Frame decoded;
    assert(decodeRtu(bytes, encodeRtu(q, bytes), decoded));
    auto result = answer(decoded, a);
    a.tx = q.tx;
    return result;
}

Outcome Modbus::exchangeTcp(const Frame &q, Frame &a) {
    assert(q.unit() == 42 && q.tx == 77);
    TcpReader input;
    Frame decoded;
    encodeTcp(q, input.data);
    assert(input.consume(6, decoded) == TcpReader::Incomplete);
    assert(input.consume(q.size, decoded) == TcpReader::Complete);
    auto result = answer(decoded, a);
    if (wrongTx) ++a.tx;
    return result;
}

int main() {
    Settings s;
    assert(valid(s) && s.enabled && !s.inverse && s.port == 502 && s.baud == 19200);
    s.baud = 300;
    assert(valid(s) && gapUs(s) == 128334);
    s.baud = 230400;
    assert(valid(s) && gapUs(s) == 2000);
    s.baud = 9200;
    assert(!valid(s));
    s.baud = 9600;
    assert(gapUs(s) == 4011);
    s.baud = 115200;
    assert(gapUs(s) == 2000);
    s.delay = 3;
    assert(gapUs(s) == 3335);
    s.port = 80;
    assert(!valid(s));
    s.port = 1502;
    assert(valid(s));
    Trace t{};
    auto &q = t.request;
    assert(makeRequest(q, 1, 3, 0, 10));
    const uint8_t known[]{1,3,0,0,0,10,0xc5,0xcd};
    uint8_t buf[maxTcp];
    assert(encodeRtu(q, buf) == sizeof(known) && !memcmp(known, buf, sizeof(known)));
    Frame tmp;
    buf[5] ^= 1;
    assert(!decodeRtu(buf, 8, tmp));
    assert(!decodeRtu(buf, 3, tmp) && !decodeRtu(buf, 257, tmp));
    Frame vendor;
    vendor.size = maxBody;
    vendor.bytes[0] = 9;
    vendor.bytes[1] = 65;
    vendor.bytes[maxBody - 1] = 0xfe;
    assert(requestError(vendor) == 0 && encodeRtu(vendor, buf) == maxRtu);
    assert(decodeRtu(buf, maxRtu, tmp) && tmp.bytes[maxBody - 1] == 0xfe);
    assert(encodeTcp(tmp, buf) == maxTcp);

    TcpReader in;
    q.tx = 0x1234;
    for (int pass = 0; pass < 2; ++pass) {
        const size_t n = encodeTcp(q, buf);
        for (size_t i = 0; i < n; ++i) {
            assert(in.needed());
            in.data[in.used] = buf[i];
            assert(in.consume(1, tmp) == (i+1 == n ? TcpReader::Complete : TcpReader::Incomplete));
        }
        assert(tmp.tx == q.tx && tmp.size == 6 && !memcmp(q.bytes, tmp.bytes, q.size));
    }
    buf[3] = 1;
    memcpy(in.data, buf, 6);
    assert(in.consume(6, tmp) == TcpReader::Invalid);
    in.used = 0;
    in.data[3] = 0;
    in.data[5] = 255;
    assert(in.consume(6, tmp) == TcpReader::Invalid);

    assert(!makeRequest(q, 0, 4, 0, 2));
    assert(!makeRequest(q, 1, 4, 65535, 2));
    assert(!makeRequest(q, 1, 4, 0, 126));
    assert(!makeRequest(q, 1, 6, 0, 1, "65536"));
    assert(!makeRequest(q, 1, 5, 0, 1, "2"));
    assert(!makeRequest(q, 1, 16, 0, 2, "12"));
    assert(!makeRequest(q, 1, 16, 0, 2, "1, 2, 3"));
    assert(makeRequest(q, 1, 15, 2, 9, "0,0,1,1,0,0,1,1,1"));
    assert(q.bytes[6] == 2 && q.bytes[7] == 0xcc && q.bytes[8] == 1);
    assert(makeRequest(q, 1, 16, 2, 2, "17126, 0") && word(q.bytes + 7) == 0x42e6);
    ++q.bytes[6];
    assert(requestError(q) == 3);
    transact(s, t, 1);
    assert(sends == 0 && t.reply.bytes[2] == 3);
    assert(makeRequest(q, 1, 4, 0, 2));
    const uint8_t sdmRead[]{1,4,0,0,0,2,0x71,0xcb};
    assert(encodeRtu(q, buf) == sizeof(sdmRead) && !memcmp(buf, sdmRead, sizeof(sdmRead)));
    q.tx = 12;
    transact(s, t, 1);
    assert(t.reply.tx == 12 && t.reply.unit() == 1 && t.reply.size == 7);
    uint8_t measurement[7]{1,4,4,0x43,0x66,0,0};
    assert(!memcmp(measurement, t.reply.bytes, sizeof(measurement)));
    Frame mismatch = t.reply;
    mismatch.bytes[0] = 2;
    assert(!matches(q, mismatch));
    mismatch = t.reply;
    mismatch.bytes[1] = 3;
    assert(!matches(q, mismatch));
    assert(word(t.reply.bytes + 3) == 0x4366 && t.outcome == Outcome::Success);
    ++t.reply.bytes[2];
    assert(!matches(q, t.reply));
    simulated = Outcome::Timeout;
    transact(s, t, 1);
    assert(t.outcome == Outcome::Timeout && t.reply.function() == 0x84 && t.reply.bytes[2] == 11);
    s.exceptions = 0;
    transact(s, t, 1);
    assert(!t.reply.size);
    s.exceptions = 1;
    simulated = Outcome::Success;
    for (unsigned direction = 0; direction < 2; ++direction) {
        s.inverse = direction;
        s.targetIp = 0x0100000a;
        s.targetUnit = 42;
        assert(valid(s));
        for (unsigned fc : {5u, 6u, 15u, 16u}) {
            assert(makeRequest(q, 1, fc, 10, fc > 6 ? 2 : 1, fc > 6 ? "1,0" : "1"));
            const unsigned before = sends;
            transact(s, t, 77);
            assert(t.outcome == Outcome::Success && t.reply.unit() == 1 && t.reply.size == 6);
            assert(sends == before + 1);
        }
    }
    assert(makeRequest(q, 1, 4, 0, 2));
    simulated = Outcome::Exception;
    transact(s, t, 77);
    assert(t.outcome == Outcome::Exception && t.reply.unit() == 1 && t.reply.bytes[2] == 2);
    simulated = Outcome::Success;
    wrongTx = true;
    transact(s, t, 77);
    assert(t.outcome == Outcome::Invalid && t.reply.bytes[2] == 11);
    const unsigned before = sends;
    q.bytes[0] = 2;
    transact(s, t, 77);
    assert(sends == before && !t.reply.size);
    puts("PASS - RTU CRC, MBAP stream, validation, mapping, writes and exceptions");
}
