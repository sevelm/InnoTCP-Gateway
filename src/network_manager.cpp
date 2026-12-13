#include "network_manager.hpp"

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_netif.h>

#include "ethernet_bridge.hpp"
#include "hardware_profile.hpp"

#if __has_include("wifi_config.local.hpp")
#include "wifi_config.local.hpp"
#else
#define INNOTCP_WIFI_SSID ""
#define INNOTCP_WIFI_PASSWORD ""
#endif

namespace {
constexpr char hostname[] = "innotcp-gateway";
constexpr char settingsKey[] = "network_v3";
NetworkSettings networkSettings;
bool ethernetStarted = false;

bool loadPreviousSettings(Preferences &preferences, NetworkSettings &stored) {
    if (preferences.isKey("network_v2")) {
        return preferences.getBytes("network_v2", &stored, sizeof(stored)) == sizeof(stored);
    }

    NetworkSettingsV1 legacy;
    if (!preferences.isKey("network_v1") ||
        preferences.getBytes("network_v1", &legacy, sizeof(legacy)) != sizeof(legacy)) {
        return false;
    }
    static_cast<NetworkSettingsV1 &>(stored) = legacy;
    stored.bridgeEnabled = false;
    return true;
}

bool writeSettings(Preferences &preferences, const NetworkSettings &settings) {
    return preferences.putBytes(settingsKey, &settings, sizeof(settings)) == sizeof(settings);
}

void loadNetworkSettings() {
    strlcpy(networkSettings.ssid, INNOTCP_WIFI_SSID, sizeof(networkSettings.ssid));
    strlcpy(networkSettings.password, INNOTCP_WIFI_PASSWORD, sizeof(networkSettings.password));
    networkSettings.wlanEnabled = networkSettings.ssid[0] != '\0';

    Preferences preferences;
    if (!preferences.begin("gateway")) {
        return;
    }
    NetworkSettings stored;
    const bool migrate = !preferences.isKey(settingsKey);
    if (migrate) {
        if (!loadPreviousSettings(preferences, stored)) {
            return;
        }
        // Older versions saved the old AP default even on a LAN-only edit.
        // Only migrate the factory SSID without a password. V3 honors every OFF.
        if (!stored.apEnabled && stored.apPassword[0] == '\0' &&
            strncmp(stored.apSsid, NetworkSettings{}.apSsid, sizeof(stored.apSsid)) == 0) {
            stored.apEnabled = true;
            Serial.println("WLAN-AP: Enabled the default InnoTCP-Gateway access point.");
        }
    } else if (preferences.getBytes(settingsKey, &stored, sizeof(stored)) != sizeof(stored)) {
        return;
    }
    if (!stored.wlanEnabled) {
        stored.bridgeEnabled = false;
    }
    if (migrate && !writeSettings(preferences, stored)) {
        Serial.println("Network settings migration could not be saved. Retrying on next boot.");
    }
    networkSettings = stored;
}

esp_ip4_addr_t readIPv4(const char *interfaceKey) {
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey(interfaceKey);
    esp_netif_ip_info_t info{};
    if (netif != nullptr && esp_netif_get_ip_info(netif, &info) == ESP_OK) {
        return info.ip;
    }
    return {};
}

void handleNetworkEvent(WiFiEvent_t event) {
    switch (event) {
        case ARDUINO_EVENT_ETH_START:
            if (!networkSettings.bridgeEnabled) {
                ETH.setHostname(hostname);
            }
            break;
        case ARDUINO_EVENT_ETH_CONNECTED:
            Serial.println("LAN: Link aktiv");
            break;
        case ARDUINO_EVENT_ETH_GOT_IP:
            Serial.printf("LAN: http://%s/\n", ETH.localIP().toString().c_str());
            break;
        case ARDUINO_EVENT_ETH_DISCONNECTED:
            Serial.println("LAN: Link getrennt");
            break;
        case ARDUINO_EVENT_WIFI_STA_GOT_IP:
            Serial.printf("WLAN: http://%s/\n", WiFi.localIP().toString().c_str());
            break;
        default:
            break;
    }
}

void startWireless() {
    WiFi.persistent(false);
    if (!networkSettings.wlanEnabled && !networkSettings.apEnabled) {
        return;
    }

    const wifi_mode_t mode = networkSettings.apEnabled
        ? (networkSettings.wlanEnabled ? WIFI_AP_STA : WIFI_AP)
        : WIFI_STA;
    if (!WiFi.mode(mode)) {
        Serial.println("WLAN: Initialisierung fehlgeschlagen");
        return;
    }

    if (networkSettings.apEnabled) {
        const IPAddress apAddress(10, 10, 10, 11);
        const char *password = networkSettings.apPassword[0] ? networkSettings.apPassword : nullptr;
        if (WiFi.softAPConfig(apAddress, apAddress, IPAddress(255, 255, 255, 0)) &&
            WiFi.softAP(networkSettings.apSsid, password)) {
            Serial.printf("WLAN-AP: http://%s/\n", WiFi.softAPIP().toString().c_str());
        } else {
            WiFi.enableAP(false);
            Serial.println("WLAN-AP: Start fehlgeschlagen");
        }
    }

    if (networkSettings.wlanEnabled) {
        WiFi.setHostname(hostname);
        WiFi.setAutoReconnect(true);
        if (networkSettings.bridgeEnabled) {
            WiFi.setSleep(false);
        }
        const auto &settings = networkSettings.wlan;
        if (settings.useStatic &&
            !WiFi.config(IPAddress(settings.address), IPAddress(settings.gateway),
                         IPAddress(settings.netmask), IPAddress(settings.dns1),
                         IPAddress(settings.dns2))) {
            Serial.println("WLAN: Statische IP konnte nicht gesetzt werden");
        }
        WiFi.begin(networkSettings.ssid, networkSettings.password);
    }
}
}

const NetworkSettings &getNetworkSettings() {
    return networkSettings;
}

bool saveNetworkSettings(const NetworkSettings &settings) {
    Preferences preferences;
    return preferences.begin("gateway") && writeSettings(preferences, settings);
}

NetworkStatus getNetworkStatus() {
    NetworkStatus status{};
    status.ethernetStarted = ethernetStarted;
    status.ethernetLinked = ethernetStarted && ETH.linkUp();
    if (status.ethernetLinked && !networkSettings.bridgeEnabled) {
        status.ethernetIp = readIPv4("ETH_DEF");
    }

    status.wifiConfigured = networkSettings.wlanEnabled;
    status.wifiConnected = status.wifiConfigured && WiFi.status() == WL_CONNECTED;
    if (status.wifiConnected) {
        status.wifiIp = readIPv4("WIFI_STA_DEF");
    }
    return status;
}

void startNetwork() {
    loadNetworkSettings();
    WiFi.onEvent(handleNetworkEvent);
    startWireless();

    pinMode(Hardware::ethernetEnablePin, OUTPUT);
    digitalWrite(Hardware::ethernetEnablePin, HIGH);
    delay(1000);

    if (networkSettings.bridgeEnabled) {
        ethernetStarted = startEthernetBridge();
        if (!ethernetStarted) {
            Serial.println("LAN: Bridge initialization failed");
        }
        return;
    }

    ethernetStarted = ETH.begin(Hardware::ethernetPhyAddress, -1, Hardware::ethernetMdcPin,
                                Hardware::ethernetMdioPin, Hardware::ethernetPhyType,
                                Hardware::ethernetClockMode);
    if (!ethernetStarted) {
        Serial.println("LAN: Initialisierung fehlgeschlagen");
        return;
    }

    const auto &settings = networkSettings.lan;
    if (settings.useStatic &&
        !ETH.config(IPAddress(settings.address), IPAddress(settings.gateway),
                    IPAddress(settings.netmask), IPAddress(settings.dns1),
                    IPAddress(settings.dns2))) {
        Serial.println("LAN: Statische IP konnte nicht gesetzt werden");
    }
}
