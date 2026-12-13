#pragma once

#include "ipv4_bridge.hpp"

namespace BridgeClients {
struct Device {
    uint32_t ip = 0; // Host byte order.
    uint32_t seenAt = 0;
    uint8_t mac[6]{};
    char name[64]{};
};

void begin();
// Called only on the TCP/IP thread. Returns at most one known IP to recheck.
uint32_t publish(const IPv4Bridge &bridge, uint32_t address, uint32_t mask, uint32_t router);
bool get(size_t index, Device &device);
// Local DNS and flash access are kept off the TCP/IP and web server threads.
void service();
}
