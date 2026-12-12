#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <ETH.h>
#include <WiFi.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <lwip/inet.h>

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
    lan["mac"] = status.ethernetStarted ? ETH.macAddress() : String{};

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
    uint8_t mac[6]{};
    char wifiMac[18]{};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
        snprintf(wifiMac, sizeof(wifiMac), "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
    wlan["mac"] = wifiMac;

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
    if (!parseIpSettings(request, configuration.lan)) {
        request->send(400, textType, "Bitte gültige IPv4-Adressen und eine passende Subnetzmaske eingeben.");
        return;
    }
    if (!saveNetworkSettings(configuration)) {
        request->send(500, textType, "Die LAN-Einstellungen konnten nicht gespeichert werden.");
        return;
    }

    String nextAddress;
    if (configuration.lan.useStatic) {
        nextAddress = IPAddress(configuration.lan.address).toString();
    }
    sendRestartResponse(request, "LAN-Einstellungen gespeichert. Das Gateway startet neu.", nextAddress.c_str());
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
            request->send(400, textType, "Bitte einen gültigen WLAN-Namen und ein passendes Passwort eingeben.");
            return;
        }
        strlcpy(configuration.ssid, ssid.c_str(), sizeof(configuration.ssid));
        strlcpy(configuration.password, password.c_str(), sizeof(configuration.password));
        if (!parseIpSettings(request, configuration.wlan)) {
            request->send(400, textType, "Bitte gültige IPv4-Adressen und eine passende Subnetzmaske eingeben.");
            return;
        }
    }
    if (!saveNetworkSettings(configuration)) {
        request->send(500, textType, "Die WLAN-Einstellungen konnten nicht gespeichert werden.");
        return;
    }
    sendRestartResponse(request, "WLAN-Einstellungen gespeichert. Das Gateway startet neu.");
}

void saveAccessPoint(AsyncWebServerRequest *request) {
    if (!allowWebChange(request)) {
        return;
    }

    NetworkSettings configuration = getNetworkSettings();
    configuration.apEnabled = formValue(request, "enabled") == "1";
    const String ssid = formValue(request, "ssid");
    if (ssid.isEmpty() || ssid.length() > 32) {
        request->send(400, textType, "Der Name des Access Points muss 1 bis 32 Bytes lang sein.");
        return;
    }
    String password = formValue(request, "password");
    if (password.isEmpty()) {
        password = configuration.apPassword;
    }
    if ((configuration.apEnabled || !password.isEmpty()) &&
        (password.length() < 8 || password.length() > 63)) {
        request->send(400, textType, "Für den Access Point ist ein Passwort mit 8 bis 63 Bytes nötig.");
        return;
    }

    strlcpy(configuration.apSsid, ssid.c_str(), sizeof(configuration.apSsid));
    strlcpy(configuration.apPassword, password.c_str(), sizeof(configuration.apPassword));
    if (!saveNetworkSettings(configuration)) {
        request->send(500, textType, "Der Access Point konnte nicht gespeichert werden.");
        return;
    }
    sendRestartResponse(request, "Access Point gespeichert. Das Gateway startet neu.");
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
            request->send(503, textType, "Die WLAN-Suche konnte nicht gestartet werden.");
            return;
        }
    }
    request->send(202, textType, "Suche läuft.");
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
        request->send(503, textType, "Die WLAN-Suche wurde abgebrochen.");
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
    server.on("/api/network", HTTP_GET, sendNetwork);
    server.on("/api/network/lan", HTTP_POST, saveLan);
    server.on("/api/network/wlan", HTTP_POST, saveWlan);
    server.on("/api/network/ap", HTTP_POST, saveAccessPoint);
    server.on("/api/network/scan", HTTP_POST, startScan);
    server.on("/api/network/scan", HTTP_GET, sendScan);
}
