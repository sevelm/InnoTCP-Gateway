#include <Arduino.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "A_Task_Low.hpp"
#include "network_manager.hpp"

namespace {
constexpr char logTag[] = "Task_Low";

const char *ethernetState(const NetworkStatus &status) {
    if (!status.ethernetStarted) {
        return "Initialisierung fehlgeschlagen";
    }
    if (!status.ethernetLinked) {
        return "kein Link";
    }
    return status.ethernetIp.addr == 0 ? "warte auf DHCP" : "verbunden";
}
}

void A_Task_Low(void *) {
    while (true) {
        const NetworkStatus status = getNetworkStatus();
        const char *wifiState = "nicht eingerichtet";
        if (status.wifiConfigured) {
            wifiState = status.wifiConnected ? "verbunden" : "keine Verbindung";
        }

        ESP_LOGI(logTag, "ETH IP : " IPSTR " (%s)",
                 IP2STR(&status.ethernetIp), ethernetState(status));
        ESP_LOGI(logTag, "WIFI IP: " IPSTR " (%s)",
                 IP2STR(&status.wifiIp), wifiState);

        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}
