#include "bridge_clients.hpp"

#include <algorithm>
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_system.h>
#include <lwip/sockets.h>
#include <unistd.h>

#include "bridge_dns.hpp"

namespace {
using BridgeClients::Device;
constexpr size_t capacity = IPv4Bridge::capacity;
constexpr char storageKey[] = "bridge_hints";

// Only the IPs are retained. The forwarding table is never populated from
// flash: a device has to answer on the isolated RJ45 port first.
struct Addresses {
    uint32_t network;
    uint32_t mask;
    uint32_t router;
    uint32_t ips[capacity];
};
Addresses saved{};
Addresses current{};
bool checkingHints = false;
Device devices[capacity]{};
uint32_t revisions[capacity]{};
uint32_t lastLookup[capacity]{};
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

bool reverseLookup(uint32_t ip, uint32_t server, char (&name)[64]) {
    const int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return false;
    sockaddr_in remote{};
    remote.sin_family = AF_INET;
    remote.sin_port = htons(53);
    remote.sin_addr.s_addr = htonl(server);
    timeval wait{0, 250000};
    uint8_t request[64];
    const uint16_t id = esp_random();
    const size_t length = BridgeDns::query(request, ip, id);
    bool found = false;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait)) == 0 &&
        connect(fd, reinterpret_cast<sockaddr *>(&remote), sizeof(remote)) == 0 &&
        send(fd, request, length, 0) == static_cast<ssize_t>(length)) {
        uint8_t reply[512];
        const int bytes = recv(fd, reply, sizeof(reply), 0);
        found = bytes > 0 && BridgeDns::readName(reply, bytes, ip, id, name);
    }
    close(fd);
    return found;
}
}

void BridgeClients::begin() {
    Preferences prefs;
    if (prefs.begin("gateway", true) && prefs.isKey(storageKey) &&
        prefs.getBytesLength(storageKey) == sizeof(saved)) {
        prefs.getBytes(storageKey, &saved, sizeof(saved));
    }
}

uint32_t BridgeClients::publish(const IPv4Bridge &bridge, uint32_t address, uint32_t mask, uint32_t router) {
    static size_t probeIndex = 0;
    const uint32_t now = millis();
    uint32_t next = 0;
    portENTER_CRITICAL(&lock);
    if (bridge.state() != IPv4Bridge::State::Active) {
        current = {};
        checkingHints = false;
        probeIndex = 0;
        portEXIT_CRITICAL(&lock);
        return 0;
    }
    current.network = address & mask;
    current.mask = mask;
    current.router = router;
    for (size_t i = 0; i < capacity; ++i) {
        const auto &src = bridge.clientAt(i);
        auto &dest = devices[i];
        if (current.ips[i] != src.ip || memcmp(dest.mac, src.mac, 6) != 0) {
            dest = {};
            dest.ip = current.ips[i] = src.ip;
            memcpy(dest.mac, src.mac, 6);
            revisions[i] = lastLookup[i] = 0;
        }
        if (!dest.ip || revisions[i] == src.lastSeen) continue;
        revisions[i] = src.lastSeen;
        dest.seenAt = now;
        if (src.host[0]) memcpy(dest.name, src.host, sizeof(dest.name));
    }
    if (saved.network == current.network && saved.mask == mask && saved.router == router) {
        while (!next && probeIndex < 2 * capacity) next = saved.ips[probeIndex++ % capacity];
    } else {
        probeIndex = 2 * capacity;
    }
    // Let all previous devices reply before replacing their addresses.
    checkingHints = next != 0;
    portEXIT_CRITICAL(&lock);
    return next;
}

bool BridgeClients::get(size_t index, Device &device) {
    if (index >= capacity) return false;
    portENTER_CRITICAL(&lock);
    const bool present = current.ips[index] != 0;
    if (present) device = devices[index];
    portEXIT_CRITICAL(&lock);
    return present;
}

void BridgeClients::service() {
    static uint32_t lastWrite = 0;
    const uint32_t now = millis();
    Addresses snapshot{};
    Device pending;
    bool canSave;
    size_t index = capacity;
    portENTER_CRITICAL(&lock);
    snapshot = current;
    canSave = !checkingHints;
    for (size_t i = 0; i < capacity; ++i) {
        if (current.ips[i] && !devices[i].name[0] &&
            (!lastLookup[i] || now - lastLookup[i] >= 60000)) {
            index = i;
            lastLookup[i] = now;
            pending = devices[i];
            break;
        }
    }
    portEXIT_CRITICAL(&lock);
    if (!snapshot.mask) return;

    // Store a stable set independent of the order in which clients responded.
    // Throttle writes, and don't overwrite the hints with an empty link.
    if (canSave && (!lastWrite || now - lastWrite >= 60000)) {
        std::sort(snapshot.ips, snapshot.ips + capacity, [](uint32_t a, uint32_t b) { return a > b; });
        if (snapshot.ips[0] && memcmp(&snapshot, &saved, sizeof(saved)) != 0) {
            lastWrite = now;
            Preferences prefs;
            if (prefs.begin("gateway") && prefs.putBytes(storageKey, &snapshot, sizeof(snapshot)) == sizeof(snapshot)) {
                portENTER_CRITICAL(&lock);
                saved = snapshot;
                portEXIT_CRITICAL(&lock);
            }
        }
    }
    if (index == capacity) return;
    const uint32_t dns = ntohl(static_cast<uint32_t>(WiFi.dnsIP(0)));
    if (!dns || (dns & snapshot.mask) != snapshot.network) return;
    char name[64]{};
    if (!reverseLookup(pending.ip, dns, name)) return;
    portENTER_CRITICAL(&lock);
    auto &device = devices[index];
    if (current.ips[index] == pending.ip && memcmp(device.mac, pending.mac, 6) == 0 && !device.name[0]) {
        memcpy(device.name, name, sizeof(device.name));
    }
    portEXIT_CRITICAL(&lock);
}
