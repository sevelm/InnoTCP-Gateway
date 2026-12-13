#include "modbus_transport.hpp"

namespace Modbus {

void transact(const Settings &config, Trace &trace, uint16_t tcpId) {
    const Frame &q = trace.request;
    Frame &reply = trace.reply;
    reply = Frame{};
    // Unit 0 would broadcast writes to every device on a multidrop bus.
    const uint8_t error = (!q.unit() || q.unit() > 254) ? 0x0a : requestError(q);
    if (error) {
        reply = exception(q, error);
        trace.outcome = Outcome::Invalid;
        return;
    }
    if (config.inverse) {
        Frame tcp;
        if (!mapRequest(config, q, tcpId, tcp)) {
            trace.outcome = Outcome::Invalid;
            return;
        }
        trace.outcome = exchangeTcp(tcp, reply);
        if (trace.outcome == Outcome::Success && !mapReply(q, tcp, reply))
            trace.outcome = Outcome::Invalid;
    } else {
        trace.outcome = exchangeSerial(q, reply);
    }
    if (trace.outcome == Outcome::Success) {
        if (reply.function() & 0x80) trace.outcome = Outcome::Exception;
    } else {
        reply = config.exceptions ? exception(q, trace.outcome == Outcome::Unavailable ? 0x0a : 0x0b)
                                  : Frame{};
    }
}

} // namespace Modbus
