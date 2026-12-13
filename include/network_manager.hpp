#pragma once

#include <esp_netif_ip_addr.h>

struct IPv4Settings {
    uint32_t address = 0;
    uint32_t netmask = 0;
    uint32_t gateway = 0;
    uint32_t dns1 = 0;
    uint32_t dns2 = 0;
    bool useStatic = false;
};

struct NetworkSettingsV1 {
    IPv4Settings lan;
    IPv4Settings wlan;
    char ssid[33]{};
    char password[65]{};
    char apSsid[33] = "InnoTCP-Gateway";
    char apPassword[64]{};
    bool wlanEnabled = false;
    bool apEnabled = true;
};

struct NetworkSettings : NetworkSettingsV1 {
    bool bridgeEnabled = false;
};

struct NetworkStatus {
    bool ethernetStarted;
    bool ethernetLinked;
    esp_ip4_addr_t ethernetIp;
    bool wifiConfigured;
    bool wifiConnected;
    esp_ip4_addr_t wifiIp;
};

void startNetwork();
NetworkStatus getNetworkStatus();
const NetworkSettings &getNetworkSettings();
bool saveNetworkSettings(const NetworkSettings &settings);
