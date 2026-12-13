#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <WiFi.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <lwip/inet.h>

#include "ethernet_bridge.hpp"
#include "network_manager.hpp"
#include "web_auth.hpp"
#include "web_routes.hpp"

namespace {
constexpr char textType[] = "text/plain; charset=utf-8";
bool scanning = false;
bool restoreStationMode = false;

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
    bridge["clients"] = bridgeClientCount();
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

void finishScan() {
    WiFi.scanDelete();
    if (restoreStationMode) {
        WiFi.enableSTA(false);
    }
    scanning = false;
    restoreStationMode = false;
}

void startScan(AsyncWebServerRequest *request) {
    if (!allowWebChange(request)) {
        return;
    }
    if (!scanning || WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
        if (scanning) {
            finishScan();
        }
        restoreStationMode = (WiFi.getMode() & WIFI_MODE_STA) == 0;
        scanning = true;
        if (WiFi.scanNetworks(true) != WIFI_SCAN_RUNNING) {
            finishScan();
            request->send(503, textType, "The WiFi scan could not be started.");
            return;
        }
    }
    request->send(202, textType, "Scanning...");
}

void sendScan(AsyncWebServerRequest *request) {
    if (!requireWebSession(request)) {
        return;
    }
    JsonDocument document;
    JsonArray networks = document["networks"].to<JsonArray>();
    const int count = scanning ? WiFi.scanComplete() : 0;
    if (count == WIFI_SCAN_RUNNING) {
        document["running"] = true;
        sendJson(request, document, 202);
        return;
    }
    if (count < 0) {
        finishScan();
        request->send(503, textType, "The WiFi scan was interrupted.");
        return;
    }

    for (int index = 0; index < count && networks.size() < 30; ++index) {
        const String ssid = WiFi.SSID(index);
        if (!ssid.isEmpty()) {
            JsonObject entry = networks.add<JsonObject>();
            entry["ssid"] = ssid;
            entry["rssi"] = WiFi.RSSI(index);
            entry["secure"] = WiFi.encryptionType(index) != WIFI_AUTH_OPEN;
        }
    }
    if (scanning) {
        finishScan();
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
