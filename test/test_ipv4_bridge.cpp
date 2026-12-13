// Host test: g++ -std=c++11 -Iinclude src/ipv4_bridge.cpp test/test_ipv4_bridge.cpp -o bridge_test
#include "ipv4_bridge.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
using Route = IPv4Bridge::Route;
using State = IPv4Bridge::State;
const uint8_t wifi[] = {2, 0, 0, 0, 0, 1};
const uint8_t port[] = {2, 0, 0, 0, 0, 2};
const uint8_t router[] = {2, 0, 0, 0, 0, 3};
const uint8_t first[] = {2, 0, 0, 0, 0, 4};
const uint8_t second[] = {2, 0, 0, 0, 0, 5};
const uint8_t broadcast[] = {255, 255, 255, 255, 255, 255};
constexpr uint32_t wifiIp = 0xc0a80034;
constexpr uint32_t routerIp = 0xc0a800fa;
constexpr uint32_t firstIp = 0xc0a8003c;
constexpr uint32_t secondIp = 0xc0a8003d;

void put16(uint8_t *p, uint16_t value) {
    p[0] = value >> 8;
    p[1] = value;
}

void put32(uint8_t *p, uint32_t value) {
    put16(p, value >> 16);
    put16(p + 2, value);
}

uint16_t udpChecksum(const uint8_t *ip, size_t udpLength) {
    uint32_t sum = 17 + udpLength;
    for (size_t i = 12; i < 20 + udpLength; i += 2) sum += (ip[i] << 8) | ip[i + 1];
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return ~sum;
}

struct Frame {
    uint8_t bytes[286]{};
    uint8_t *ip = bytes + 14;
    uint8_t *udp = bytes + 34;
    uint8_t *bootp = bytes + 42;

    Frame(const uint8_t *source, const uint8_t *destination, uint32_t from, uint32_t to) {
        memcpy(bytes, destination, 6);
        memcpy(bytes + 6, source, 6);
        put16(bytes + 12, 0x0800);
        ip[0] = 0x45;
        put16(ip + 2, sizeof(bytes) - 14);
        ip[9] = 17;
        put32(ip + 12, from);
        put32(ip + 16, to);
        put16(udp + 4, sizeof(bytes) - 34);
    }

    void dhcp(uint8_t type, const uint8_t *client, uint32_t offered = 0) {
        const bool reply = type == 2 || type == 5 || type == 6;
        put16(udp, reply ? 67 : 68);
        put16(udp + 2, reply ? 68 : 67);
        bootp[0] = reply ? 2 : 1;
        bootp[1] = 1;
        bootp[2] = 6;
        put32(bootp + 16, offered);
        memcpy(bootp + 28, client, 6);
        put32(bootp + 236, 0x63825363);
        bootp[240] = 53;
        bootp[241] = 1;
        bootp[242] = type;
        bootp[243] = 255;
        put16(udp + 6, udpChecksum(ip, sizeof(bytes) - 34));
    }
};

void checkDhcp(IPv4Bridge &bridge) {
    // Two clients request addresses concurrently. Replies arrive in reverse order.
    for (const uint8_t *mac : {first, second}) {
        Frame discover(mac, broadcast, 0, 0xffffffff);
        discover.dhcp(1, mac);
        assert(bridge.fromEthernet(discover.bytes, sizeof(discover.bytes)) == Route::WiFi);
        assert(memcmp(discover.bytes + 6, wifi, 6) == 0);
        assert(memcmp(discover.bootp + 28, mac, 6) == 0);
        assert(discover.bootp[10] == 0x80);
        assert(udpChecksum(discover.ip, sizeof(discover.bytes) - 34) == 0);
    }
    for (const uint8_t *mac : {second, first}) {
        const uint32_t address = mac == first ? firstIp : secondIp;
        Frame ack(router, broadcast, routerIp, 0xffffffff);
        ack.dhcp(5, mac, address);
        assert(bridge.fromWiFi(ack.bytes, sizeof(ack.bytes)) == Route::Ethernet);
        assert(memcmp(ack.bytes, mac, 6) == 0);
    }
    assert(bridge.clientCount() == 2);
    Frame own(router, broadcast, routerIp, 0xffffffff);
    own.dhcp(5, wifi, wifiIp);
    assert(bridge.fromWiFi(own.bytes, sizeof(own.bytes)) == Route::Local);
    Frame renew(second, router, secondIp, routerIp);
    renew.dhcp(3, second);
    put32(renew.bootp + 12, secondIp);
    assert(bridge.fromEthernet(renew.bytes, sizeof(renew.bytes)) == Route::WiFi);
    assert(renew.bootp[10] == 0);
}

void checkDelivery(IPv4Bridge &bridge) {
    Frame toFirst(router, wifi, routerIp, firstIp);
    Frame toSecond(router, wifi, routerIp, secondIp);
    assert(bridge.fromWiFi(toFirst.bytes, sizeof(toFirst.bytes)) == Route::Ethernet);
    assert(memcmp(toFirst.bytes, first, 6) == 0);
    assert(bridge.fromWiFi(toSecond.bytes, sizeof(toSecond.bytes)) == Route::Ethernet);
    assert(memcmp(toSecond.bytes, second, 6) == 0);
    Frame upstream(first, router, firstIp, 0x08080808);
    assert(bridge.fromEthernet(upstream.bytes, sizeof(upstream.bytes)) == Route::WiFi);
    assert(memcmp(upstream.bytes, router, 6) == 0);
    assert(memcmp(upstream.bytes + 6, wifi, 6) == 0);
    Frame management(first, wifi, firstIp, wifiIp);
    assert(bridge.fromEthernet(management.bytes, sizeof(management.bytes)) == Route::Local);
    Frame answer(wifi, first, wifiIp, firstIp);
    assert(bridge.isWiredDestination(answer.bytes, sizeof(answer.bytes)));
    Frame home(router, wifi, routerIp, wifiIp);
    assert(bridge.fromWiFi(home.bytes, sizeof(home.bytes)) == Route::Local);
    Frame discovery(router, wifi, routerIp, 0xc0a800ff);
    assert(bridge.fromWiFi(discovery.bytes, sizeof(discovery.bytes)) == Route::LocalAndEthernet);
    assert(memcmp(discovery.bytes, broadcast, 6) == 0);
    Frame multicast(router, wifi, routerIp, 0xe00000fb);
    const uint8_t mdns[] = {1, 0, 0x5e, 0, 0, 0xfb};
    assert(bridge.fromWiFi(multicast.bytes, sizeof(multicast.bytes)) == Route::LocalAndEthernet);
    assert(memcmp(multicast.bytes, mdns, 6) == 0);
}

void checkStaticAndArp(IPv4Bridge &bridge) {
    uint8_t arp[42];
    bridge.makeProbe(arp);
    memcpy(arp + 6, first, 6);
    memcpy(arp + 22, first, 6);
    put32(arp + 28, firstIp);
    assert(bridge.fromEthernet(arp, sizeof(arp)) == Route::WiFi);
    assert(memcmp(arp + 6, wifi, 6) == 0 && memcmp(arp + 22, wifi, 6) == 0);
    memcpy(arp, wifi, 6);
    memcpy(arp + 6, router, 6);
    put16(arp + 20, 2);
    memcpy(arp + 22, router, 6);
    put32(arp + 28, routerIp);
    memcpy(arp + 32, wifi, 6);
    put32(arp + 38, firstIp);
    assert(bridge.fromWiFi(arp, sizeof(arp)) == Route::Ethernet);
    assert(memcmp(arp, first, 6) == 0 && memcmp(arp + 32, first, 6) == 0);
    Frame moved(second, router, firstIp, routerIp);
    assert(bridge.fromEthernet(moved.bytes, sizeof(moved.bytes)) == Route::WiFi);
    Frame reply(router, wifi, routerIp, firstIp);
    assert(bridge.fromWiFi(reply.bytes, sizeof(reply.bytes)) == Route::Ethernet);
    assert(memcmp(reply.bytes, second, 6) == 0 && bridge.clientCount() == 1);
}

void checkRecovery(IPv4Bridge &bridge) {
    // The router may still have the station MAC cached for a silent host.
    Frame incoming(router, wifi, routerIp, firstIp);
    assert(bridge.fromWiFi(incoming.bytes, sizeof(incoming.bytes)) == Route::Resolve);
    uint8_t arp[42];
    bridge.makeProbe(arp);
    assert(memcmp(arp + 38, incoming.ip + 16, 4) == 0);
    memcpy(arp, port, 6);
    memcpy(arp + 6, first, 6);
    put16(arp + 20, 2);
    memcpy(arp + 22, first, 6);
    put32(arp + 28, firstIp);
    memcpy(arp + 32, port, 6);
    put32(arp + 38, 0);
    assert(bridge.fromEthernet(arp, sizeof(arp)) == Route::Drop);
    assert(bridge.fromWiFi(incoming.bytes, sizeof(incoming.bytes)) == Route::Ethernet);
    assert(memcmp(incoming.bytes, first, 6) == 0);
    for (uint8_t index = 1; index <= 17; ++index) {
        const uint8_t address[] = {2, 0, 0, 0, 1, index};
        Frame traffic(address, router, firstIp + index, routerIp);
        assert(bridge.fromEthernet(traffic.bytes, sizeof(traffic.bytes)) == Route::WiFi);
    }
    assert(bridge.clientCount() == 16);
    Frame expired(router, wifi, routerIp, firstIp);
    assert(bridge.fromWiFi(expired.bytes, sizeof(expired.bytes)) == Route::Resolve);
}
}

int main() {
    IPv4Bridge bridge;
    bridge.start(wifi, port, wifiIp, 0xffffff00, routerIp);
    uint8_t probe[42];
    bridge.makeProbe(probe);
    assert(bridge.fromWiFi(probe, sizeof(probe)) == Route::Drop);
    bridge.finishCheck();
    assert(bridge.state() == State::Loop);
    bridge.start(wifi, port, wifiIp, 0xffffff00, routerIp);
    bridge.finishCheck();
    checkDhcp(bridge);
    checkDelivery(bridge);
    bridge.start(wifi, port, wifiIp, 0xffffff00, routerIp);
    assert(bridge.clientCount() == 0);
    bridge.finishCheck();
    checkStaticAndArp(bridge);
    bridge.start(wifi, port, wifiIp, 0xffffff00, routerIp);
    bridge.finishCheck();
    checkRecovery(bridge);
    Frame truncated(first, broadcast, 0, 0xffffffff);
    truncated.dhcp(1, first);
    for (size_t length = 0; length < sizeof(truncated.bytes); ++length) {
        assert(bridge.fromEthernet(truncated.bytes, length) == Route::Drop);
    }
    Frame loop(router, broadcast, routerIp, 0xffffffff);
    assert(bridge.fromEthernet(loop.bytes, sizeof(loop.bytes)) == Route::Drop);
    assert(bridge.state() == State::Loop);
    puts("PASS: loop detection, DHCP, UDP checksum, ARP, IP reassignment, Web UI, unicast and discovery");
}
