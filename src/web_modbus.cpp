#include "web_routes.hpp"

#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <WiFi.h>
#include <esp_system.h>
#include <esp_timer.h>

#include "A_Task_MB.hpp"
#include "network_manager.hpp"
#include "web_auth.hpp"

namespace {
using namespace Modbus;
using Request = AsyncWebServerRequest;
constexpr char plain[] = "text/plain; charset=utf-8";

template<typename T>
bool number(Request *r, const char *key, T &value, unsigned max, unsigned min = 0) {
    const String raw = formValue(r, key);
    if (!raw.length() || raw.length() > 8) return false;
    unsigned n = 0;
    for (unsigned i = 0; i < raw.length(); ++i) {
        if (raw[i] < '0' || raw[i] > '9') return false;
        n = n * 10 + raw[i] - '0';
        if (n > max) return false;
    }
    if (n < min) return false;
    value = n;
    return true;
}

void getSettings(Request *r) {
    if (!requireWebSession(r)) return;
    const auto &s = settings();
    JsonDocument d;
    d["enabled"] = s.enabled;
    d["inverse"] = s.inverse;
    d["exceptions"] = s.exceptions;
    d["port"] = s.port;
    d["targetIp"] = s.targetIp ? IPAddress(s.targetIp).toString() : String{};
    d["targetPort"] = s.targetPort;
    d["targetUnit"] = s.targetUnit;
    d["localUnit"] = s.localUnit;
    d["baud"] = s.baud;
    d["parity"] = String(s.parity);
    d["stop"] = s.stop;
    d["timeout"] = s.timeout;
    d["delay"] = s.delay;
    d["gapUs"] = gapUs(s);
    sendJson(r, d);
}

void changeSettings(Request *r) {
    if (!allowWebChange(r)) return;
    Settings s;
    const String parity = formValue(r, "parity");
    if (parity.length() != 1 || !number(r, "baud", s.baud, 230400, 300) ||
        !number(r, "port", s.port, 65535, 1) || !number(r, "enabled", s.enabled, 1) ||
        !number(r, "inverse", s.inverse, 1) || !number(r, "exceptions", s.exceptions, 1) ||
        !number(r, "targetPort", s.targetPort, 65535, 1) ||
        !number(r, "localUnit", s.localUnit, 254, 1) ||
        !number(r, "targetUnit", s.targetUnit, 255) ||
        !number(r, "stop", s.stop, 2) || !number(r, "delay", s.delay, 254) ||
        !number(r, "timeout", s.timeout, 60000, 1)) {
        r->send(400, plain, "Check the serial settings, port and unit IDs.");
        return;
    }
    s.parity = parity[0];
    const String ip = formValue(r, "targetIp");
    if (ip.length()) {
        IPAddress target;
        const auto net = getNetworkStatus();
        if (!target.fromString(ip) || target.toString() != ip || !uint32_t(target) ||
            uint32_t(target) == net.wifiIp.addr || uint32_t(target) == net.ethernetIp.addr ||
            target == WiFi.softAPIP()) {
            r->send(400, plain, "Enter the IPv4 address of a different TCP device.");
            return;
        }
        s.targetIp = target;
    }
    if (!valid(s)) {
        r->send(400, plain, "Check the target address and serial settings. Port 80 is reserved for HTTP.");
        return;
    }
    const Status state = status();
    if (state.manualPending || state.scanUnit) {
        r->send(409, plain, "Finish the manual request or stop the scan before restarting.");
        return;
    }
    if (!save(s)) {
        r->send(500, plain, "Could not save Modbus settings.");
        return;
    }
    sendRestartResponse(r, "Modbus settings saved. Restarting the gateway.");
}

String hexBody(const Frame &f) {
    static const char digits[] = "0123456789ABCDEF";
    String hex;
    hex.reserve(f.size * 2);
    for (size_t i = 0; i < f.size; ++i) {
        hex += digits[f.bytes[i] >> 4];
        hex += digits[f.bytes[i] & 15];
    }
    return hex;
}

void describe(JsonObject o, const Trace &t) {
    static const char *const sources[] = {"TCP", "RTU", "Web", "Scan"};
    static const char *const results[] = {"OK", "Exception", "Timeout", "CRC / frame", "Invalid", "Unavailable"};
    o["id"] = t.sequence;
    o["at"] = t.atMs;
    o["ms"] = t.elapsed;
    o["from"] = sources[unsigned(t.source)];
    o["result"] = results[unsigned(t.outcome)];
    o["tx"] = t.request.tx;
    o["request"] = hexBody(t.request);
    o["reply"] = hexBody(t.reply);
    if (!settings().inverse && t.request.unit() && t.request.unit() <= 254 && !requestError(t.request)) {
        o["requestCrc"] = crc16(t.request.bytes, t.request.size);
        if (t.outcome == Outcome::Success || t.outcome == Outcome::Exception)
            o["replyCrc"] = crc16(t.reply.bytes, t.reply.size);
    }
}

const char *resetReason() {
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON: return "Power on";
        case ESP_RST_SW: return "Software restart";
        case ESP_RST_EXT: return "External reset";
        case ESP_RST_PANIC: return "Panic";
        case ESP_RST_BROWNOUT: return "Brownout";
        case ESP_RST_TASK_WDT: case ESP_RST_INT_WDT: case ESP_RST_WDT: return "Watchdog";
        case ESP_RST_DEEPSLEEP: return "Deep sleep";
        default: return "Other";
    }
}

void monitor(Request *r) {
    if (!requireWebSession(r)) return;
    const Status s = status();
    JsonDocument d;
    d["ready"] = s.serialReady;
    d["listening"] = s.listening;
    d["clients"] = s.clients;
    d["busy"] = s.busy;
    d["pending"] = s.manualPending;
    d["scan"] = s.scanUnit;
    d["end"] = s.scanEnd;
    d["success"] = s.success;
    d["timeout"] = s.timeout;
    d["exceptions"] = s.exceptions;
    d["errors"] = s.errors;
    d["badFrames"] = s.badFrames;
    d["rxBytes"] = s.rxBytes;
    d["txBytes"] = s.txBytes;
    d["idleLow"] = s.idleLow;
    if (s.txEdges >= 0) {
        d["txEdges"] = s.txEdges;
        d["rxEdges"] = s.rxEdges;
    }
    d["uptime"] = uint32_t(esp_timer_get_time() / 1000000);
    d["reset"] = resetReason();
    auto found = d["responding"].to<JsonArray>();
    auto missing = d["missing"].to<JsonArray>();
    for (unsigned id = 1; id <= 254; ++id) {
        if (s.units[id] == 1) found.add(id);
        if (s.units[id] == 2) missing.add(id);
    }
    Trace t;
    if (readTrace(s.lastManual, t)) describe(d["manual"].to<JsonObject>(), t);
    auto log = d["log"].to<JsonArray>();
    size_t bytes = 0;
    for (unsigned i = 0; i < s.entries; ++i) {
        if (!readTrace(s.newest - i, t)) break;
        bytes += t.request.size + t.reply.size;
        if (bytes > 1500) break;
        describe(log.add<JsonObject>(), t);
    }
    sendJson(r, d);
}

void requestOnce(Request *r) {
    if (!allowWebChange(r)) return;
    Frame q;
    uint8_t unit, function;
    uint16_t address, count;
    if (!number(r, "unit", unit, 254, 1) || !number(r, "function", function, 16, 1) ||
        !number(r, "address", address, 65535) || !number(r, "count", count, 1968, 1) ||
        (settings().inverse && unit != settings().localUnit) ||
        !makeRequest(q, unit, function, address, count, formValue(r, "values").c_str())) {
        r->send(400, plain, "Invalid unit, address, quantity or write values.");
        return;
    }
    if (function > 4 && formValue(r, "confirm") != "write") {
        r->send(400, plain, "Confirm the write before sending.");
        return;
    }
    if (!enqueue(q)) {
        r->send(409, plain, "RS485 is unavailable or another test is in progress.");
        return;
    }
    r->send(202, plain, "Request queued.");
}

void control(Request *r) {
    if (!allowWebChange(r)) return;
    const String action = formValue(r, "action");
    if (action == "clear") clearMonitor();
    else if (action == "stop") stopScan();
    else if (action == "scan") {
        uint8_t first, last;
        if (!number(r, "first", first, 254, 1) || !number(r, "last", last, 254, 1) || first > last) {
            r->send(400, plain, "Choose an ascending address range from 1 to 254.");
            return;
        }
        if (!startScan(first, last)) {
            r->send(409, plain, "RTU scan unavailable. Check the direction and pending requests.");
            return;
        }
    } else {
        r->send(400, plain, "Unknown monitor action.");
        return;
    }
    r->send(200, plain, "OK");
}
} // namespace

void registerModbusRoutes(AsyncWebServer &server) {
    server.on("/api/modbus/status", HTTP_GET, monitor);
    server.on("/api/modbus/request", HTTP_POST, requestOnce);
    server.on("/api/modbus/control", HTTP_POST, control);
    // This ESPAsyncWebServer version also matches subpaths by default.
    const auto exact = [](Request *r) { return r->url() == "/api/modbus"; };
    server.on("/api/modbus", HTTP_GET, getSettings).setFilter(exact);
    server.on("/api/modbus", HTTP_POST, changeSettings).setFilter(exact);
}
