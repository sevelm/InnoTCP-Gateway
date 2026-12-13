#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <WiFi.h>
#include <atomic>
#include <esp_netif.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/inet.h>

#include "bridge_clients.hpp"
#include "ethernet_bridge.hpp"
#include "network_manager.hpp"
#include "web_auth.hpp"
#include "web_routes.hpp"

namespace {
constexpr char textType[] = "text/plain; charset=utf-8";
constexpr uint16_t maxScanResults = 30;
struct ScanNetwork {
    char ssid[33];
    int32_t rssi;
    bool secure;
};

// AsyncTCP serializes the HTTP handlers. While running, only the scan task
// touches the records. Keep the last result available for repeated GETs.
std::atomic<bool> scanRunning{false};
ScanNetwork scanRecords[maxScanResults]{};
uint16_t scanCount = 0;
esp_err_t scanError = ESP_OK;

bool parseAddress(const String &value, uint32_t &address, bool optional = false) {
    if (optional && value.isEmpty()) {
        address = 0;
        return true;
    }
    IPAddress binary;
    if (!binary.fromString(value.c_str()) || binary.toString() != value) {
        return false;
    }
    address = static_cast<uint32_t>(binary);
    return true;
}

bool parseIpSettings(AsyncWebServerRequest *request, IPv4Settings &settings) {
    settings.useStatic = formValue(request, "static") == "1";
    if (!settings.useStatic) {
        return true;
    }

    if (!parseAddress(formValue(request, "address"), settings.address) ||
        !parseAddress(formValue(request, "netmask"), settings.netmask) ||
        !parseAddress(formValue(request, "gateway"), settings.gateway, true) ||
        !parseAddress(formValue(request, "dns1"), settings.dns1, true) ||
        !parseAddress(formValue(request, "dns2"), settings.dns2, true)) {
        return false;
    }
    const uint32_t address = ntohl(settings.address);
    const uint32_t mask = ntohl(settings.netmask);
    const uint32_t hostMask = ~mask;
    const uint32_t host = address & hostMask;
    if (address == 0 || (address >> 24) >= 224 || mask == 0 ||
        (hostMask & (hostMask + 1)) != 0 ||
        (hostMask > 1 && (host == 0 || host == hostMask))) {
        return false;
    }

    return settings.gateway == 0 ||
           (settings.gateway & settings.netmask) == (settings.address & settings.netmask);
}

bool validStationPassword(const String &password) {
    if (password.isEmpty() || (password.length() >= 8 && password.length() <= 63)) {
        return true;
    }
    if (password.length() != 64) {
        return false;
    }
    for (unsigned int index = 0; index < password.length(); ++index) {
        if (!isxdigit(static_cast<unsigned char>(password[index]))) {
            return false;
        }
    }
    return true;
}

void fillIpSettings(JsonObject entry, const IPv4Settings &configuration, const char *interfaceKey) {
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey(interfaceKey);
    esp_netif_ip_info_t info{};
    esp_netif_dns_info_t dns1{};
    esp_netif_dns_info_t dns2{};
    if (netif != nullptr) {
        esp_netif_get_ip_info(netif, &info);
        esp_netif_get_dns_info(netif, ESP_NETIF_DNS_MAIN, &dns1);
        esp_netif_get_dns_info(netif, ESP_NETIF_DNS_BACKUP, &dns2);
    }

    entry["static"] = configuration.useStatic;
    entry["address"] = IPAddress(configuration.useStatic ? configuration.address : info.ip.addr).toString();
    entry["netmask"] = IPAddress(configuration.useStatic ? configuration.netmask : info.netmask.addr).toString();
    entry["gateway"] = IPAddress(configuration.useStatic ? configuration.gateway : info.gw.addr).toString();
    entry["dns1"] = IPAddress(configuration.useStatic ? configuration.dns1 : dns1.ip.u_addr.ip4.addr).toString();
    entry["dns2"] = IPAddress(configuration.useStatic ? configuration.dns2 : dns2.ip.u_addr.ip4.addr).toString();
    entry["currentAddress"] = IPAddress(info.ip.addr).toString();
}

String macAddress(esp_mac_type_t interface) {
    uint8_t mac[6]{};
    char text[18]{};
    if (esp_read_mac(mac, interface) == ESP_OK) {
        snprintf(text, sizeof(text), "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
    return text;
}

void sendNetwork(AsyncWebServerRequest *request) {
    if (!requireWebSession(request)) {
        return;
    }

    const NetworkSettings &configuration = getNetworkSettings();
    const NetworkStatus status = getNetworkStatus();
    JsonDocument document;
    JsonObject lan = document["lan"].to<JsonObject>();
    fillIpSettings(lan, configuration.lan, "ETH_DEF");
    lan["started"] = status.ethernetStarted;
    lan["linked"] = status.ethernetLinked;
    lan["mac"] = macAddress(ESP_MAC_ETH);

    JsonObject bridge = document["bridge"].to<JsonObject>();
    bridge["enabled"] = configuration.bridgeEnabled;
    JsonArray devices = bridge["devices"].to<JsonArray>();
    if (configuration.bridgeEnabled) {
        BridgeClients::Device device;
        for (size_t i = 0; i < IPv4Bridge::capacity; ++i) {
            if (!BridgeClients::get(i, device)) continue;
            char mac[18];
            snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
                     device.mac[0], device.mac[1], device.mac[2],
                     device.mac[3], device.mac[4], device.mac[5]);
            JsonObject entry = devices.add<JsonObject>();
            entry["ip"] = IPAddress(htonl(device.ip)).toString();
            entry["mac"] = mac;
            entry["name"] = device.name;
            entry["lastSeenSeconds"] = (millis() - device.seenAt) / 1000;
        }
    }
    bridge["clients"] = devices.size();
    bridge["active"] = bridgeState() == IPv4Bridge::State::Active;
    bridge["status"] = configuration.bridgeEnabled ? bridgeStatusText(status) : "Disabled";

    JsonObject wlan = document["wlan"].to<JsonObject>();
    fillIpSettings(wlan, configuration.wlan, "WIFI_STA_DEF");
    wlan["enabled"] = configuration.wlanEnabled;
    wlan["connected"] = status.wifiConnected;
    wlan["ssid"] = configuration.ssid;
    wlan["hasPassword"] = configuration.password[0] != '\0';
    if (status.wifiConnected) {
        const int32_t rssi = WiFi.RSSI();
        wlan["connectedSsid"] = WiFi.SSID();
        wlan["rssi"] = rssi;
        wlan["signal"] = constrain(2 * (rssi + 100), 0, 100);
    }
    wlan["mac"] = macAddress(ESP_MAC_WIFI_STA);

    JsonObject ap = document["ap"].to<JsonObject>();
    ap["enabled"] = configuration.apEnabled;
    ap["ssid"] = configuration.apSsid;
    ap["hasPassword"] = configuration.apPassword[0] != '\0';
    ap["address"] = configuration.apEnabled ? WiFi.softAPIP().toString() : String{};
    sendJson(request, document);
}

void saveLan(AsyncWebServerRequest *request) {
    if (!allowWebChange(request)) {
        return;
    }
    NetworkSettings configuration = getNetworkSettings();
    if (configuration.bridgeEnabled) {
        request->send(409, textType, "Turn off the bridge before changing Ethernet settings.");
        return;
    }
    if (!parseIpSettings(request, configuration.lan)) {
        request->send(400, textType, "Enter valid IPv4 addresses and a matching subnet mask.");
        return;
    }
    if (!saveNetworkSettings(configuration)) {
        request->send(500, textType, "The Ethernet settings could not be saved.");
        return;
    }

    String nextAddress;
    if (configuration.lan.useStatic) {
        nextAddress = IPAddress(configuration.lan.address).toString();
    }
    sendRestartResponse(request, "Ethernet settings saved. The gateway is restarting.", nextAddress.c_str());
}

void saveBridge(AsyncWebServerRequest *request) {
    if (!allowWebChange(request)) return;
    const String enabled = formValue(request, "enabled");
    if (enabled != "1" && enabled != "0") {
        request->send(400, textType, "Select a bridge mode.");
        return;
    }
    NetworkSettings configuration = getNetworkSettings();
    const NetworkStatus status = getNetworkStatus();
    configuration.bridgeEnabled = enabled == "1";
    if (configuration.bridgeEnabled && (!status.wifiConnected || !status.wifiIp.addr)) {
        request->send(409, textType, "Connect to WiFi before enabling the bridge.");
        return;
    }
    if (!saveNetworkSettings(configuration)) {
        request->send(500, textType, "The bridge settings could not be saved.");
        return;
    }

    String nextAddress;
    if (configuration.bridgeEnabled && status.ethernetIp.addr &&
        request->client()->localIP() == IPAddress(status.ethernetIp.addr)) {
        nextAddress = IPAddress(status.wifiIp.addr).toString();
    }
    sendRestartResponse(request, "Bridge settings saved. The gateway is restarting.", nextAddress.c_str());
}

void saveWlan(AsyncWebServerRequest *request) {
    if (!allowWebChange(request)) {
        return;
    }

    NetworkSettings configuration = getNetworkSettings();
    configuration.wlanEnabled = formValue(request, "enabled") == "1";
    if (configuration.wlanEnabled) {
        const String ssid = formValue(request, "ssid");
        String password = formValue(request, "password");
        if (password.isEmpty() && ssid == configuration.ssid &&
            formValue(request, "clearPassword") != "1") {
            password = configuration.password;
        }
        if (ssid.isEmpty() || ssid.length() > 32 || !validStationPassword(password)) {
            request->send(400, textType, "Enter a valid WiFi network name and password.");
            return;
        }
        strlcpy(configuration.ssid, ssid.c_str(), sizeof(configuration.ssid));
        strlcpy(configuration.password, password.c_str(), sizeof(configuration.password));
        if (!parseIpSettings(request, configuration.wlan)) {
            request->send(400, textType, "Enter valid IPv4 addresses and a matching subnet mask.");
            return;
        }
    } else {
        configuration.bridgeEnabled = false;
    }
    if (!saveNetworkSettings(configuration)) {
        request->send(500, textType, "The WiFi settings could not be saved.");
        return;
    }
    String nextAddress;
    if (configuration.wlanEnabled && configuration.wlan.useStatic &&
        request->client()->localIP() == WiFi.localIP()) {
        nextAddress = IPAddress(configuration.wlan.address).toString();
    }
    sendRestartResponse(request, "WiFi settings saved. The gateway is restarting.", nextAddress.c_str());
}

void saveAccessPoint(AsyncWebServerRequest *request) {
    if (!allowWebChange(request)) {
        return;
    }

    NetworkSettings configuration = getNetworkSettings();
    configuration.apEnabled = formValue(request, "enabled") == "1";
    const String ssid = formValue(request, "ssid");
    if (ssid.isEmpty() || ssid.length() > 32) {
        request->send(400, textType, "The access point name must be 1 to 32 bytes long.");
        return;
    }
    String password = formValue(request, "password");
    if (formValue(request, "open") == "1") {
        password.clear();
    } else if (password.isEmpty()) {
        password = configuration.apPassword;
    }
    if ((!password.isEmpty() || formValue(request, "protected") == "1") &&
        (password.length() < 8 || password.length() > 63)) {
        request->send(400, textType, "Use a password between 8 and 63 bytes.");
        return;
    }

    strlcpy(configuration.apSsid, ssid.c_str(), sizeof(configuration.apSsid));
    strlcpy(configuration.apPassword, password.c_str(), sizeof(configuration.apPassword));
    if (!saveNetworkSettings(configuration)) {
        request->send(500, textType, "The access point settings could not be saved.");
        return;
    }
    String nextAddress;
    if (!configuration.apEnabled && getNetworkSettings().apEnabled &&
        request->client()->localIP() == WiFi.softAPIP()) {
        const auto status = getNetworkStatus();
        const uint32_t address = status.wifiIp.addr ? status.wifiIp.addr : status.ethernetIp.addr;
        if (address) nextAddress = IPAddress(address).toString();
    }
    sendRestartResponse(request, "Access point settings saved. The gateway is restarting.", nextAddress.c_str());
}

void rememberNetwork(const String &ssid, int32_t rssi, bool secure) {
    if (ssid.isEmpty()) return;

    // Multiple access points can advertise the same network. Keep the best
    // signal, but don't merge open and protected networks with the same name.
    for (uint16_t i = 0; i < scanCount; ++i) {
        auto &record = scanRecords[i];
        if (record.secure == secure && ssid == record.ssid) {
            if (rssi > record.rssi) record.rssi = rssi;
            return;
        }
    }
    if (scanCount == maxScanResults) return;
    auto &record = scanRecords[scanCount++];
    ssid.toCharArray(record.ssid, sizeof(record.ssid));
    record.rssi = rssi;
    record.secure = secure;
}

esp_err_t scanPass(wifi_scan_type_t type) {
    wifi_scan_config_t config{};
    config.scan_type = type;
    config.channel = 0;  // All channels allowed by the driver.
    config.home_chan_dwell_time = 50;
    if (type == WIFI_SCAN_TYPE_ACTIVE) {
        // Use the InnoChargeLC timings for the normal scan.
        config.scan_time.active.min = 60;
        config.scan_time.active.max = 150;
    } else {
        // Listen for beacons even if no access point answered the probes.
        // Count hidden APs for diagnostics, but never offer an empty SSID.
        config.show_hidden = true;
        config.scan_time.passive = 260;
    }

    // The core's scan-done handler takes ownership of the IDF list. Clear the
    // previous completion bit before starting, then read the core's copy once.
    WiFi.scanDelete();
    esp_err_t error = esp_wifi_scan_start(&config, false);
    if (error == ESP_ERR_WIFI_STATE) {
        // The driver prioritizes a station connection already in progress.
        vTaskDelay(pdMS_TO_TICKS(500));
        error = esp_wifi_scan_start(&config, false);
    }
    if (error != ESP_OK) return error;

    if (!WiFi.waitStatusBits(WIFI_SCAN_DONE_BIT, 6000)) {
        esp_wifi_scan_stop();
        WiFi.waitStatusBits(WIFI_SCAN_DONE_BIT, 500);
        WiFi.scanDelete();
        return ESP_ERR_WIFI_TIMEOUT;
    }
    const int16_t count = WiFi.scanComplete();
    if (count < 0) {
        WiFi.scanDelete();
        return ESP_FAIL;
    }
    scanCount = 0;
    for (int16_t i = 0; i < count && i <= UINT8_MAX; ++i) {
        rememberNetwork(WiFi.SSID(i), WiFi.RSSI(i), WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
    }
    WiFi.scanDelete();
    Serial.printf("[WiFiScan] %s: read=%d, listed=%u\n",
                  type == WIFI_SCAN_TYPE_ACTIVE ? "Active" : "Passive",
                  count, static_cast<unsigned>(scanCount));
    return ESP_OK;
}

esp_err_t scanNetworks() {
    if (!WiFi.enableSTA(true)) {
        return ESP_ERR_WIFI_NOT_STARTED;
    }
    if (!WiFi.waitStatusBits(STA_STARTED_BIT, 2000)) {
        return ESP_ERR_TIMEOUT;
    }

    wifi_country_t country{};
    if (esp_wifi_get_country(&country) == ESP_OK && country.nchan > 0) {
        Serial.printf("[WiFiScan] Country %.2s, channels %u-%u\n", country.cc,
                      static_cast<unsigned>(country.schan),
                      static_cast<unsigned>(country.schan + country.nchan - 1));
    }

    const esp_err_t error = scanPass(WIFI_SCAN_TYPE_ACTIVE);
    if (error != ESP_OK || scanCount != 0) return error;
    return scanPass(WIFI_SCAN_TYPE_PASSIVE);
}

void wifiScanTask(void *) {
    const uint32_t started = millis();
    const wifi_mode_t previousMode = WiFi.getMode();
    Serial.printf("[WiFiScan] Starting (AP=%d, STA=%d)\n",
                  !!(previousMode & WIFI_MODE_AP), !!(previousMode & WIFI_MODE_STA));
    scanCount = 0;
    scanError = scanNetworks();
    // A scan before the first Save temporarily adds STA to AP-only mode.
    // Restore it even when the browser has already left the page.
    if (!(previousMode & WIFI_MODE_STA) && !WiFi.enableSTA(false)) {
        Serial.println("[WiFiScan] Could not restore the previous WiFi mode.");
    }
    Serial.printf("[WiFiScan] %s, %u networks, %lu ms\n", esp_err_to_name(scanError),
                  static_cast<unsigned>(scanCount), static_cast<unsigned long>(millis() - started));
    scanRunning.store(false);
    vTaskDelete(nullptr);
}

void startScan(AsyncWebServerRequest *request) {
    if (!allowWebChange(request)) {
        return;
    }
    if (!scanRunning.exchange(true) &&
        xTaskCreatePinnedToCore(wifiScanTask, "Task_WiFiScan", 6144, nullptr, 2, nullptr, 1) != pdPASS) {
        scanError = ESP_ERR_NO_MEM;
        scanCount = 0;
        scanRunning.store(false);
        request->send(503, textType, "Not enough memory to start the WiFi scan.");
        return;
    }
    request->send(202, textType, "Scanning...");
}

void sendScan(AsyncWebServerRequest *request) {
    if (!requireWebSession(request)) {
        return;
    }
    JsonDocument document;
    JsonArray networks = document["networks"].to<JsonArray>();
    if (scanRunning.load()) {
        document["running"] = true;
        sendJson(request, document, 202);
        return;
    }
    if (scanError != ESP_OK) {
        const String message = String("WiFi scan failed (") + esp_err_to_name(scanError) + ").";
        request->send(503, textType, message);
        return;
    }

    for (uint16_t index = 0; index < scanCount; ++index) {
        const auto &record = scanRecords[index];
        JsonObject entry = networks.add<JsonObject>();
        entry["ssid"] = record.ssid;
        entry["rssi"] = record.rssi;
        entry["secure"] = record.secure;
    }
    document["running"] = false;
    sendJson(request, document);
}
}

void registerNetworkRoutes(AsyncWebServer &server) {
    server.on("/api/network/lan", HTTP_POST, saveLan);
    server.on("/api/network/bridge", HTTP_POST, saveBridge);
    server.on("/api/network/wlan", HTTP_POST, saveWlan);
    server.on("/api/network/ap", HTTP_POST, saveAccessPoint);
    server.on("/api/network/scan", HTTP_POST, startScan);
    server.on("/api/network/scan", HTTP_GET, sendScan);
    server.on("/api/network", HTTP_GET, sendNetwork)
        .setFilter([](AsyncWebServerRequest *request) { return request->url() == "/api/network"; });
}
