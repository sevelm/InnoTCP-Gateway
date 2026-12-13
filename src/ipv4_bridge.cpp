#include "ipv4_bridge.hpp"

#include <string.h>

namespace {
constexpr size_t ethernetSize = 14;
constexpr uint16_t arpType = 0x0806;
constexpr uint16_t ipv4Type = 0x0800;
constexpr size_t macSize = 6;

// Ethernet headers and IPv4 options need not be word-aligned on the ESP32.
uint16_t read16(const uint8_t *bytes) {
    return (bytes[0] << 8) | bytes[1];
}

uint32_t read32(const uint8_t *bytes) {
    return (uint32_t(read16(bytes)) << 16) | read16(bytes + 2);
}

void write16(uint8_t *bytes, uint16_t value) {
    bytes[0] = value >> 8;
    bytes[1] = value;
}

bool sameMac(const uint8_t *a, const uint8_t *b) {
    return memcmp(a, b, macSize) == 0;
}

bool validArp(const uint8_t *frame, size_t length) {
    const uint8_t *arp = frame + ethernetSize;
    return length >= 42 && read16(arp) == 1 && read16(arp + 2) == ipv4Type &&
           arp[4] == 6 && arp[5] == 4 && (read16(arp + 6) == 1 || read16(arp + 6) == 2) &&
           sameMac(arp + 8, frame + 6);
}

bool validIPv4(const uint8_t *ip, size_t length) {
    if (length < 20 || (ip[0] >> 4) != 4) {
        return false;
    }
    const size_t headerLength = (ip[0] & 15) * 4;
    const size_t packetLength = read16(ip + 2);
    return headerLength >= 20 && headerLength <= packetLength && packetLength <= length;
}

// Only inspect complete, unfragmented Ethernet DHCP packets. Leave the client
// hardware address and option 61 intact so the router can allocate distinct leases.
uint8_t *dhcpMessage(uint8_t *ip) {
    if (ip[9] != 17 || (read16(ip + 6) & 0x3fff) != 0) {
        return nullptr;
    }
    const size_t headerLength = (ip[0] & 15) * 4;
    const size_t remaining = read16(ip + 2) - headerLength;
    uint8_t *udp = ip + headerLength;
    if (remaining < 248 || read16(udp + 4) != remaining) {
        return nullptr;
    }
    uint8_t *message = udp + 8;
    const bool request = read16(udp) == 68 && read16(udp + 2) == 67 && message[0] == 1;
    const bool reply = read16(udp) == 67 && read16(udp + 2) == 68 && message[0] == 2;
    if ((request || reply) && message[1] == 1 && message[2] == 6 &&
        read32(message + 236) == 0x63825363) {
        return message;
    }
    return nullptr;
}

uint8_t dhcpType(const uint8_t *message, char *hostname = nullptr) {
    const uint8_t *end = message - 8 + read16(message - 4);
    const uint8_t *option = message + 240;
    uint8_t type = 0;
    while (option < end) {
        const uint8_t code = *option++;
        if (code == 0) continue;
        if (code == 255 || option == end) break;
        const unsigned length = *option++;
        if (length > static_cast<unsigned>(end - option)) break;
        if (code == 53 && length == 1) type = *option;
        if (hostname && code == 12 && length && length < sizeof(IPv4Bridge::Client::host)) {
            bool valid = true;
            for (unsigned i = 0; i < length; ++i) {
                const uint8_t c = option[i];
                if (c < 32 || c > 126) valid = false;
            }
            if (valid) {
                memcpy(hostname, option, length);
                hostname[length] = '\0';
            }
        }
        option += length;
    }
    return type;
}

void requestBroadcastReply(uint8_t *message) {
    // A unicast OFFER to the wired MAC cannot reach a normal WiFi station.
    // Renewals with a valid ciaddr can already use the learned IPv4 mapping.
    if (read32(message + 12) != 0 || (message[10] & 0x80)) {
        return;
    }
    message[10] |= 0x80;
    uint8_t *checksum = message - 2;
    if (read16(checksum) != 0) {
        uint32_t sum = (0xffffu - read16(checksum)) + 0x8000u;
        sum = (sum & 0xffffu) + (sum >> 16);
        write16(checksum, sum == 0xffffu ? 0xffffu : 0xffffu - sum);
    }
}
}

void IPv4Bridge::start(const uint8_t *stationMac, const uint8_t *portMac,
                       uint32_t ip, uint32_t mask, uint32_t router) {
    memcpy(wifiMac, stationMac, macSize);
    memcpy(ethernetMac, portMac, macSize);
    stationIp = ip;
    netmask = mask;
    gateway = router;
    probeTarget = router ? router : ip;
    stop();
    currentState = State::Checking;
}

void IPv4Bridge::stop() {
    currentState = State::Waiting;
    sequence = 0;
    for (auto &client : clients) {
        client = Client{};
    }
}

void IPv4Bridge::makeProbe(uint8_t (&frame)[42]) const {
    // At link-up, check for a second path to the router. Later the same
    // ARP probe can recover a quiet client's mapping after a restart.
    memset(frame, 0, sizeof(frame));
    memset(frame, 0xff, macSize);
    memcpy(frame + 6, ethernetMac, macSize);
    write16(frame + 12, arpType);
    write16(frame + 14, 1);
    write16(frame + 16, ipv4Type);
    frame[18] = macSize;
    frame[19] = 4;
    write16(frame + 20, 1);
    memcpy(frame + 22, ethernetMac, macSize);
    write16(frame + 38, probeTarget >> 16);
    write16(frame + 40, probeTarget);
}

bool IPv4Bridge::makeClientProbe(uint32_t address, uint8_t (&frame)[42]) const {
    if (currentState != State::Active || !isHost(address) || findAddress(address)) return false;
    makeProbe(frame);
    write16(frame + 38, address >> 16);
    write16(frame + 40, address);
    return true;
}

void IPv4Bridge::finishCheck() {
    if (currentState == State::Checking) {
        currentState = State::Active;
    }
}

IPv4Bridge::Client *IPv4Bridge::findClient(const uint8_t *mac) {
    for (auto &entry : clients) {
        if (entry.lastSeen && sameMac(entry.mac, mac)) return &entry;
    }
    return nullptr;
}

const IPv4Bridge::Client *IPv4Bridge::findAddress(uint32_t ip) const {
    if (!ip) return nullptr;
    for (const auto &entry : clients) {
        if (entry.ip == ip) return &entry;
    }
    return nullptr;
}

IPv4Bridge::Client &IPv4Bridge::remember(const uint8_t *mac, uint32_t address) {
    Client *client = findClient(mac);
    if (!client) {
        client = clients;
        for (auto &entry : clients) {
            if (entry.lastSeen < client->lastSeen) client = &entry;
        }
        *client = Client{};
        memcpy(client->mac, mac, macSize);
    }
    if (address && client->ip != address) {
        for (auto &entry : clients) {
            if (entry.ip == address) entry.ip = 0;
        }
        client->ip = address;
    }
    client->lastSeen = ++sequence;
    return *client;
}

unsigned IPv4Bridge::clientCount() const {
    unsigned count = 0;
    for (const auto &entry : clients) {
        if (entry.ip) ++count;
    }
    return count;
}

bool IPv4Bridge::isBroadcast(uint32_t address) const {
    return address == 0xffffffffu || address == (stationIp | ~netmask);
}

bool IPv4Bridge::isHost(uint32_t address) const {
    return address && address != stationIp && address != gateway && !isBroadcast(address) &&
           (address & netmask) == (stationIp & netmask) && (address & ~netmask) != 0;
}

void IPv4Bridge::checkSource(const uint8_t *mac, uint32_t ip) {
    if (sameMac(mac, wifiMac) || (ip && (ip == gateway || ip == stationIp))) {
        currentState = State::Loop;
    }
}

IPv4Bridge::Route IPv4Bridge::fromEthernet(uint8_t *frame, size_t length) {
    if (length < ethernetSize || (frame[6] & 1) || sameMac(frame + 6, ethernetMac)) {
        return Route::Drop;
    }
    uint8_t *sourceMac = frame + 6;
    uint8_t *packet = frame + ethernetSize;
    const uint16_t type = read16(frame + 12);
    if (type == arpType && validArp(frame, length)) {
        const uint32_t sender = read32(packet + 14);
        const uint32_t target = read32(packet + 24);
        checkSource(sourceMac, sender);
        if ((currentState != State::Active && currentState != State::Checking) ||
            (sender && !isHost(sender))) return Route::Drop;
        // A quiet device may only announce its IP once, immediately at link-up.
        // Learn locally during the loop check, but never forward before it passes.
        if (sender) remember(sourceMac, sender);
        if (currentState != State::Active || sameMac(frame, ethernetMac)) return Route::Drop;
        if (target == stationIp) return Route::Local;
        if (target != sender && findAddress(target)) return Route::Drop;
        memcpy(packet + 8, wifiMac, macSize);
    } else if (type == ipv4Type && validIPv4(packet, length - ethernetSize)) {
        const uint32_t sender = read32(packet + 12);
        const uint32_t target = read32(packet + 16);
        checkSource(sourceMac, sender);
        uint8_t *dhcp = dhcpMessage(packet);
        if (dhcp && dhcp[0] == 2) currentState = State::Loop;
        if (currentState != State::Active && currentState != State::Checking) return Route::Drop;
        if (dhcp) {
            if (!sameMac(dhcp + 28, sourceMac)) return Route::Drop;
            if (currentState == State::Checking) return Route::DeferDhcp;
            auto &client = remember(sourceMac, isHost(sender) ? sender : 0);
            if (dhcpType(dhcp, client.host) == 7) client.ip = 0; // RELEASE
            requestBroadcastReply(dhcp);
        } else {
            if (!isHost(sender)) return Route::Drop;
            remember(sourceMac, sender);
            if (currentState != State::Active) return Route::Drop;
            if (target == stationIp) return Route::Local;
            if (findAddress(target)) return Route::Drop;
        }
    } else {
        return Route::Drop;
    }
    memcpy(sourceMac, wifiMac, macSize);
    return Route::WiFi;
}

IPv4Bridge::Route IPv4Bridge::fromWiFi(uint8_t *frame, size_t length) {
    if (length < ethernetSize) return Route::Drop;
    if (sameMac(frame + 6, ethernetMac)) {
        currentState = State::Loop;
        return Route::Drop;
    }
    if (currentState != State::Active) return Route::Local;
    if (sameMac(frame + 6, wifiMac)) return Route::Drop;

    uint8_t *packet = frame + ethernetSize;
    const uint16_t type = read16(frame + 12);
    const Client *client = nullptr;
    if (type == arpType && validArp(frame, length)) {
        const uint32_t target = read32(packet + 24);
        if (target == stationIp) return Route::Local;
        if (frame[0] & 1) return Route::LocalAndEthernet;
        client = findAddress(target);
        if (!client && read16(packet + 6) == 1) {
            // The AP may have converted a broadcast ARP request to unicast.
            memset(frame, 0xff, macSize);
            memset(packet + 18, 0, macSize);
            return Route::Ethernet;
        }
        if (client) memcpy(packet + 18, client->mac, macSize);
    } else if (type == ipv4Type && validIPv4(packet, length - ethernetSize)) {
        const uint32_t target = read32(packet + 16);
        if (target == stationIp) return Route::Local;
        uint8_t *dhcp = dhcpMessage(packet);
        if (dhcp) {
            if (dhcp[0] != 2) return Route::Local;
            Client *recipient = findClient(dhcp + 28);
            if (!recipient) return Route::Local;
            const uint8_t messageType = dhcpType(dhcp);
            const uint32_t offered = read32(dhcp + 16);
            if (messageType == 5 && isHost(offered)) remember(recipient->mac, offered);
            if (messageType == 6) recipient->ip = 0; // NAK
            client = recipient;
        } else if (isBroadcast(target) || (target >> 28) == 0xe) {
            // Some APs deliver multicast and broadcasts as WiFi unicasts.
            if (isBroadcast(target)) {
                memset(frame, 0xff, macSize);
            } else {
                frame[0] = 1;
                frame[1] = 0;
                frame[2] = 0x5e;
                frame[3] = packet[17] & 0x7f;
                frame[4] = packet[18];
                frame[5] = packet[19];
            }
            return Route::LocalAndEthernet;
        } else {
            client = findAddress(target);
            if (!client && isHost(target) && sameMac(frame, wifiMac)) {
                probeTarget = target;
                return Route::Resolve;
            }
        }
    } else {
        return Route::Local;
    }
    if (!client) return Route::Local;
    memcpy(frame, client->mac, macSize);
    return Route::Ethernet;
}

bool IPv4Bridge::isWiredDestination(const uint8_t *frame, size_t length) const {
    if (currentState != State::Active || length < ethernetSize) return false;
    if (read16(frame + 12) == arpType && length >= 42) {
        return findAddress(read32(frame + 38)) != nullptr;
    }
    if (read16(frame + 12) == ipv4Type && length >= 34) {
        const Client *client = findAddress(read32(frame + 30));
        return client && sameMac(frame, client->mac);
    }
    return false;
}
