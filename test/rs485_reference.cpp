// Independent bench comparison using HardwareSerial, as in InnoChargeLC.
// No gateway, network or protocol code is linked into this read-only test.
#include <Arduino.h>

namespace {
constexpr uint8_t readL1[] = {0x01, 0x04, 0, 0, 0, 2, 0x71, 0xcb};
HardwareSerial rs485(2);
}

void setup() {
    Serial.begin(115200);
    rs485.begin(9600, SERIAL_8N1, 16, 17);
    Serial.println("Reference monitor ready. Send READ followed by LF.");
}

void loop() {
    delay(10);
    if (!Serial.available()) return;
    char command[10]{};
    Serial.readBytesUntil('\n', command, sizeof(command) - 1);
    if (strcmp(command, "READ") && strcmp(command, "READ\r")) return;
    while (rs485.available()) rs485.read();
    rs485.write(readL1, sizeof(readL1));
    rs485.flush();
    uint8_t rx[32];
    size_t n = 0;
    const auto start = millis();
    while (millis() - start < 800 && n < sizeof(rx)) {
        if (rs485.available()) rx[n++] = rs485.read();
        else delay(1);
    }
    Serial.printf("SDM630 FC04 HardwareSerial bytes=%u", unsigned(n));
    for (size_t i = 0; i < n; ++i) Serial.printf(" %02x", rx[i]);
    Serial.println();
}
