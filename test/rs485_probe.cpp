// Standalone USB test, with no Ethernet or WiFi. It never writes a register.
// The standard application and this test use the same RS485 transport.
#include <Arduino.h>
// Arduino defines a function-like word() macro that hides Modbus::word.
#undef word
#include "modbus_transport.hpp"

namespace Modbus {
static Settings config;
static unsigned received;
static unsigned errors;
static bool ready;

const Settings &settings() { return config; }
void countBadFrame() { ++errors; }
void serialTraffic(size_t, size_t count, bool) { received += count; }

void runTest() {
    Frame q, a;
    if (!ready || !makeRequest(q, 1, 4, 0, 2)) return;
    received = errors = 0;
    const auto result = exchangeSerial(q, a);
    int16_t tx = -1, rx = -1;
    serialEdges(tx, rx);
    Serial.printf("SDM630 FC04 unit=1 baud=9600 8N1 result=%u bytes=%u errors=%u edges=%d/%d",
                  unsigned(result), received, errors, tx, rx);
    if (result == Outcome::Success && a.size == 7) {
        const uint32_t bits = (uint32_t(word(a.bytes + 3)) << 16) | word(a.bytes + 5);
        float voltage;
        memcpy(&voltage, &bits, sizeof(voltage));
        Serial.printf(" L1=%.3f V", double(voltage));
    }
    Serial.println();
}
}

void setup() {
    Serial.begin(115200);
    Modbus::config.baud = 9600;
    Modbus::config.stop = 1;
    Modbus::config.timeout = 500;
    Modbus::ready = Modbus::openSerial(Modbus::config);
    Serial.println(Modbus::ready ? "RS485 monitor ready. Send READ followed by LF." : "UART2 failed.");
}

void loop() {
    if (Serial.available()) {
        char command[10]{};
        Serial.readBytesUntil('\n', command, sizeof(command) - 1);
        if (!strcmp(command, "READ") || !strcmp(command, "READ\r")) Modbus::runTest();
    }
    delay(10);
}
