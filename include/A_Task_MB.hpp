#pragma once

#include "modbus_protocol.hpp"

namespace Modbus {

enum class Source : uint8_t { Tcp, Rtu, Web, Scan };
enum class Outcome : uint8_t { Success, Exception, Timeout, Crc, Invalid, Unavailable };
struct Trace {
    Frame request;
    Frame reply;
    uint32_t sequence;
    uint32_t atMs;
    uint32_t elapsed;
    Source source;
    Outcome outcome;
};

constexpr unsigned logCapacity = 16;
struct Status {
    bool serialReady = false;
    bool listening = false;
    bool busy = false;
    bool manualPending = false;
    uint8_t clients = 0;
    uint8_t scanUnit = 0;
    uint8_t scanEnd = 0;
    uint32_t success = 0;
    uint32_t timeout = 0;
    uint32_t exceptions = 0;
    uint32_t errors = 0;
    uint32_t badFrames = 0;
    uint32_t rxBytes = 0;
    uint32_t txBytes = 0;
    int16_t txEdges = -1;
    int16_t rxEdges = -1;
    bool idleLow = false;
    uint32_t newest = 0;
    uint32_t entries = 0;
    uint32_t lastManual = 0;
    uint8_t units[255]{}; // 0 unknown, 1 responded, 2 no valid reply
};

void start();
const Settings &settings();
bool save(const Settings &config);
Status status();
bool readTrace(uint32_t sequence, Trace &entry);
void clearMonitor();
bool enqueue(const Frame &request);
bool startScan(uint8_t first, uint8_t last);
void stopScan();

} // namespace Modbus
