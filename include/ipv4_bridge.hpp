#pragma once

#include <stddef.h>
#include <stdint.h>

// All addresses in this packet processor are in host byte order. The caller
// serializes both directions on the TCP/IP thread.
class IPv4Bridge {
public:
    enum class Route { Drop, Local, WiFi, Ethernet, LocalAndEthernet, Resolve, DeferDhcp };
    enum class State { Waiting, Checking, Active, Loop };
    static constexpr size_t capacity = 16;
    struct Client {
        uint8_t mac[6]{};
        uint32_t ip = 0;
        uint32_t lastSeen = 0; // Packet sequence, independent of the platform clock.
        char host[64]{};
    };

    void start(const uint8_t *stationMac, const uint8_t *portMac,
               uint32_t ip, uint32_t mask, uint32_t router);
    void stop();
    void makeProbe(uint8_t (&frame)[42]) const;
    bool makeClientProbe(uint32_t address, uint8_t (&frame)[42]) const;
    void finishCheck();
    Route fromEthernet(uint8_t *frame, size_t length);
    Route fromWiFi(uint8_t *frame, size_t length);
    bool isWiredDestination(const uint8_t *frame, size_t length) const;

    State state() const { return currentState; }
    unsigned clientCount() const;
    const Client &clientAt(size_t index) const { return clients[index]; }

private:
    Client *findClient(const uint8_t *mac);
    const Client *findAddress(uint32_t ip) const;
    Client &remember(const uint8_t *mac, uint32_t address);
    bool isHost(uint32_t address) const;
    bool isBroadcast(uint32_t address) const;
    void checkSource(const uint8_t *mac, uint32_t ip);

    State currentState = State::Waiting;
    uint8_t wifiMac[6]{};
    uint8_t ethernetMac[6]{};
    uint32_t stationIp = 0;
    uint32_t netmask = 0;
    uint32_t gateway = 0;
    uint32_t probeTarget = 0;
    uint32_t sequence = 0;
    Client clients[capacity]{};
};
