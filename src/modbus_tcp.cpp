#include "modbus_transport.hpp"

#include <Arduino.h>
#include <lwip/sockets.h>
#include <errno.h>

#include "network_manager.hpp"

namespace Modbus {
namespace {
bool pending() {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS;
}

void drop(int &fd) {
    if (fd >= 0) lwip_close(fd);
    fd = -1;
}

bool configure(int fd) {
    const int on = 1;
    lwip_setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    return lwip_fcntl(fd, F_SETFL, O_NONBLOCK) == 0;
}

bool expired(uint32_t deadline) {
    return int32_t(millis() - deadline) >= 0;
}

bool sendFrame(int fd, const Frame &a, uint32_t deadline) {
    uint8_t bytes[maxTcp];
    const size_t size = encodeTcp(a, bytes);
    size_t sent = 0;
    while (sent < size && !expired(deadline)) {
        const int n = lwip_send(fd, bytes + sent, size - sent, 0);
        if (n > 0) sent += n;
        else if (n == 0 || !pending()) return false;
        else vTaskDelay(1);
    }
    return size && sent == size;
}

bool connectTarget(int fd, uint32_t deadline) {
    sockaddr_in endpoint{};
    endpoint.sin_family = AF_INET;
    endpoint.sin_port = htons(settings().targetPort);
    endpoint.sin_addr.s_addr = settings().targetIp;
    if (!configure(fd)) return false;
    if (lwip_connect(fd, reinterpret_cast<sockaddr *>(&endpoint), sizeof(endpoint)) == 0) return true;
    if (!pending()) return false;
    const int32_t remaining = deadline - millis();
    if (remaining <= 0) return false;
    timeval wait{remaining / 1000, remaining % 1000 * 1000};
    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(fd, &writable);
    if (lwip_select(fd + 1, nullptr, &writable, nullptr, &wait) != 1) return false;
    int error = 0;
    socklen_t len = sizeof(error);
    return lwip_getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) == 0 && !error;
}

// The setup AP serves the web interface only. Modbus/TCP has no login.
bool processNetwork(int fd, const sockaddr_in &peer) {
    sockaddr_in local{};
    socklen_t len = sizeof(local);
    if (lwip_getsockname(fd, reinterpret_cast<sockaddr *>(&local), &len) != 0) return false;
    const auto net = getNetworkStatus();
    const auto ip = local.sin_addr.s_addr;
    if (!ip || (ip != net.wifiIp.addr && ip != net.ethernetIp.addr)) return false;
    return !getNetworkSettings().apEnabled || (ntohl(peer.sin_addr.s_addr) >> 8) != 0x0a0a0a;
}
} // namespace

bool Server::listenOn(uint16_t port) {
    listener = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener < 0) return false;
    const int on = 1;
    lwip_setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (lwip_fcntl(listener, F_SETFL, O_NONBLOCK) != 0 ||
        lwip_bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) ||
        lwip_listen(listener, capacity)) {
        drop(listener);
        return false;
    }
    return true;
}

void Server::acceptOne() {
    sockaddr_in peer{};
    socklen_t length = sizeof(peer);
    int fd = lwip_accept(listener, reinterpret_cast<sockaddr *>(&peer), &length);
    if (fd < 0) return;
    if (configure(fd) && processNetwork(fd, peer)) {
        for (auto &client : clients) {
            if (client.fd >= 0) continue;
            client.fd = fd;
            client.stream.used = 0;
            client.last = millis();
            return;
        }
    }
    drop(fd);
}

uint8_t Server::count() const {
    uint8_t n = 0;
    for (const auto &client : clients) n += client.fd >= 0;
    return n;
}

int Server::receive(Frame &q) {
    acceptOne();
    for (unsigned i = 0; i < capacity; ++i) {
        const unsigned index = cursor;
        cursor = (cursor + 1) % capacity;
        auto &c = clients[index];
        if (c.fd < 0) continue;
        auto &s = c.stream;
        // Handle header and body in one pass if both have arrived.
        for (unsigned part = 0; part < 2; ++part) {
            const int n = lwip_recv(c.fd, s.data + s.used, s.needed(), 0);
            if (n <= 0) {
                if (!n || !pending() || millis() - c.last > (s.used ? 5000UL : 300000UL)) drop(c.fd);
                break;
            }
            c.last = millis();
            const auto state = s.consume(n, q);
            if (state == TcpReader::Complete) return int(index);
            if (state == TcpReader::Invalid) {
                countBadFrame();
                drop(c.fd);
                break;
            }
        }
    }
    return -1;
}

bool Server::sendReply(int index, const Frame &a) {
    auto &fd = clients[index].fd;
    if (sendFrame(fd, a, millis() + 250)) return true;
    drop(fd);
    return false;
}

Outcome exchangeTcp(const Frame &q, Frame &response) {
    static int target = -1;
    const uint32_t deadline = millis() + settings().timeout;
    if (target >= 0) {
        uint8_t byte;
        // Reject stale data and reconnect only BEFORE sending a new request.
        if (lwip_recv(target, &byte, 1, MSG_PEEK) >= 0 || !pending()) drop(target);
    }
    if (target < 0) {
        target = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (target < 0 || !connectTarget(target, deadline)) {
            drop(target);
            return expired(deadline) ? Outcome::Timeout : Outcome::Unavailable;
        }
    }
    if (!sendFrame(target, q, deadline)) {
        drop(target);
        return Outcome::Unavailable;
    }
    TcpReader input;
    while (!expired(deadline)) {
        const int n = lwip_recv(target, input.data + input.used, input.needed(), 0);
        if (n < 0 && pending()) {
            vTaskDelay(1);
            continue;
        }
        if (n <= 0) {
            drop(target);
            return Outcome::Unavailable;
        }
        const auto state = input.consume(n, response);
        if (state == TcpReader::Complete && response.tx == q.tx && matches(q, response))
            return Outcome::Success;
        if (state != TcpReader::Incomplete) {
            drop(target);
            return Outcome::Invalid;
        }
    }
    drop(target);
    return Outcome::Timeout;
}

} // namespace Modbus
