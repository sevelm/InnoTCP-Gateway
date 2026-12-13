#include "A_Task_MB.hpp"

#include <Arduino.h>
#include <Preferences.h>
#include <mutex>

#include "modbus_transport.hpp"
#include "web_routes.hpp"

namespace Modbus {
namespace {
Settings config;
Server server;
constexpr char storageKey[] = "modbus_v1";

// The task exclusively owns UART2 and all Modbus sockets. Never hold the
// monitor lock while waiting for I/O, encoding JSON or writing flash.
std::mutex guard;
using Lock = std::lock_guard<std::mutex>;
Status monitor;
Trace history[logCapacity]{};
Trace lastManual{};
Frame manual;
bool manualQueued = false;

void record(Trace &t) {
    int16_t tx = -1, rx = -1;
    const bool measured = !config.inverse && t.request.unit() && t.request.unit() <= 254 &&
                          !requestError(t.request) && serialEdges(tx, rx);
    Lock lock(guard);
    monitor.busy = false;
    if (measured) {
        monitor.txEdges = tx;
        monitor.rxEdges = rx;
    }
    t.sequence = ++monitor.newest;
    history[t.sequence % logCapacity] = t;
    if (monitor.entries < logCapacity) ++monitor.entries;
    if (t.source == Source::Web) {
        lastManual = t;
        monitor.lastManual = t.sequence;
        monitor.manualPending = false;
    }
    if (t.source == Source::Scan && monitor.scanUnit == t.request.unit()) {
        monitor.scanUnit = monitor.scanUnit < monitor.scanEnd ? monitor.scanUnit + 1 : 0;
    }
    switch (t.outcome) {
        case Outcome::Success: ++monitor.success; break;
        case Outcome::Exception: ++monitor.exceptions; break;
        case Outcome::Timeout: ++monitor.timeout; break;
        default: ++monitor.errors;
    }
    const uint8_t id = t.request.unit();
    if (id && id <= 254 && !requestError(t.request)) {
        const bool responded = t.outcome == Outcome::Success || t.outcome == Outcome::Exception;
        monitor.units[id] = responded ? 1 : 2;
    }
}

bool takeLocal(Trace &t, bool allowScan) {
    Lock lock(guard);
    if (manualQueued) {
        manualQueued = false;
        t.source = Source::Web;
        t.request = manual;
        return true;
    }
    if (!allowScan || !monitor.scanUnit) return false;
    t.source = Source::Scan;
    return makeRequest(t.request, monitor.scanUnit, 4, 0, 2);
}

void A_Task_MB(void *) {
    const bool ready = openSerial(config);
    {
        Lock lock(guard);
        monitor.serialReady = ready;
    }
    if (!ready) {
        Serial.println("[Modbus] UART2 initialization failed");
        vTaskDelete(nullptr);
        return;
    }
    Serial.printf("[Modbus] %s, %lu baud, 8%c, %u ms\n",
                  !config.enabled ? "Paused" : config.inverse ? "RTU -> TCP" : "TCP -> RTU",
                  static_cast<unsigned long>(config.baud), config.parity, config.timeout);
    bool listening = false;
    bool localTurn = false;
    uint32_t retryAt = 0;
    uint16_t tx = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(config.inverse ? 1 : 2));
        if (restartPending() || updateInProgress()) continue;
        if (config.enabled && !config.inverse && !listening && int32_t(millis() - retryAt) >= 0) {
            listening = server.listenOn(config.port);
            retryAt = millis() + 3000;
            Lock lock(guard);
            monitor.listening = listening;
        }

        Trace t{};
        int client = -1;
        if (config.inverse) {
            if (receiveSerial(t.request)) {
                if (!config.enabled || t.request.unit() != config.localUnit) continue;
                t.source = Source::Rtu;
            } else if (!takeLocal(t, false)) continue;
        } else {
            // Interleave local requests and regular traffic. A long scan
            // must not monopolize RS485 or starve under continuous PLC load.
            if (!(localTurn && takeLocal(t, true))) {
                if (listening) client = server.receive(t.request);
                if (client >= 0) t.source = Source::Tcp;
                else if (!takeLocal(t, true)) {
                    Lock lock(guard);
                    monitor.clients = server.count();
                    continue;
                }
            }
            localTurn = t.source == Source::Tcp;
        }
        {
            Lock lock(guard);
            monitor.clients = server.count();
            monitor.busy = true;
        }
        t.atMs = millis();
        transact(config, t, ++tx);
        t.elapsed = millis() - t.atMs;
        if (t.reply.size) {
            if (t.source == Source::Tcp && !server.sendReply(client, t.reply)) countBadFrame();
            if (t.source == Source::Rtu && !sendSerial(t.reply)) countBadFrame();
        }
        record(t);
    }
}
} // namespace

void start() {
    Preferences prefs;
    if (prefs.begin("gateway", true) && prefs.isKey(storageKey)) {
        Settings stored;
        if (prefs.getBytes(storageKey, &stored, sizeof(stored)) == sizeof(stored) && valid(stored))
            config = stored;
        else
            config.enabled = 0;
    }
    if (xTaskCreatePinnedToCore(A_Task_MB, "Task_MB_Operation", 9216, nullptr, 4, nullptr, 1) != pdPASS)
        Serial.println("[Modbus] Cannot start worker");
}

const Settings &settings() { return config; }

bool save(const Settings &s) {
    Preferences prefs;
    return valid(s) && prefs.begin("gateway") &&
           prefs.putBytes(storageKey, &s, sizeof(s)) == sizeof(s);
}

Status status() {
    Lock lock(guard);
    return monitor;
}

bool readTrace(uint32_t sequence, Trace &t) {
    Lock lock(guard);
    if (!sequence) return false;
    if (monitor.lastManual == sequence) {
        t = lastManual;
        return true;
    }
    if (monitor.newest - sequence >= monitor.entries) return false;
    t = history[sequence % logCapacity];
    return t.sequence == sequence;
}

void countBadFrame() {
    Lock lock(guard);
    ++monitor.badFrames;
}

void serialTraffic(size_t sent, size_t received, bool idleLow) {
    Lock lock(guard);
    monitor.txBytes += sent;
    monitor.rxBytes += received;
    if (sent) monitor.idleLow = idleLow;
}

void clearMonitor() {
    Lock lock(guard);
    monitor.success = monitor.timeout = monitor.exceptions = monitor.errors = monitor.badFrames = 0;
    monitor.entries = monitor.lastManual = 0;
    monitor.txBytes = monitor.rxBytes = 0;
    monitor.txEdges = monitor.rxEdges = -1;
    monitor.idleLow = false;
    memset(monitor.units, 0, sizeof(monitor.units));
}

bool enqueue(const Frame &q) {
    Lock lock(guard);
    if (!monitor.serialReady || monitor.manualPending || monitor.scanUnit) return false;
    manual = q;
    monitor.manualPending = manualQueued = true;
    return true;
}

bool startScan(uint8_t first, uint8_t last) {
    Lock lock(guard);
    if (config.inverse || !monitor.serialReady || monitor.manualPending ||
        monitor.scanUnit || monitor.busy || !first || first > last || last > 254) return false;
    monitor.scanUnit = first;
    monitor.scanEnd = last;
    return true;
}

void stopScan() {
    Lock lock(guard);
    monitor.scanUnit = 0;
}

} // namespace Modbus
