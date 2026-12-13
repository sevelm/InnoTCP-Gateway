#pragma once

#include "A_Task_MB.hpp"

namespace Modbus {

bool openSerial(const Settings &config);
bool serialEdges(int16_t &tx, int16_t &rx);
bool receiveSerial(Frame &q);
bool sendSerial(const Frame &frame);
Outcome exchangeSerial(const Frame &q, Frame &response);
Outcome exchangeTcp(const Frame &q, Frame &response);
void countBadFrame();
void serialTraffic(size_t sent, size_t received, bool idleLow);
void transact(const Settings &config, Trace &trace, uint16_t tcpId);

class Server {
public:
    bool listenOn(uint16_t port);
    int receive(Frame &q);
    bool sendReply(int client, const Frame &a);
    uint8_t count() const;

private:
    struct Client {
        int fd = -1;
        TcpReader stream;
        uint32_t last = 0;
    };
    void acceptOne();
    static constexpr unsigned capacity = 4;
    int listener = -1;
    unsigned cursor = 0;
    Client clients[capacity];
};

} // namespace Modbus
