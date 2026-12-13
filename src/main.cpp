#include <Arduino.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "A_Task_Low.hpp"
#include "A_Task_MB.hpp"
#include "network_manager.hpp"
#include "web_routes.hpp"

void setup() {
    Serial.begin(115200);
    Serial.printf("\nInnoTCP-Gateway %s\n", FW_VERSION_MAIN);
    startNetwork();
    Modbus::start();

    if (xTaskCreatePinnedToCore(A_Task_Web, "Task_Web_Operation", 8192,
                               nullptr, 5, nullptr, 1) != pdPASS) {
        ESP_LOGE("InnoTCP-Gateway", "WebTask konnte nicht gestartet werden");
    }
    if (xTaskCreatePinnedToCore(A_Task_Low, "Task_Low_Operation", 8192,
                               nullptr, 1, nullptr, 1) != pdPASS) {
        ESP_LOGE("InnoTCP-Gateway", "LowTask konnte nicht gestartet werden");
    }
}

void loop() {
    vTaskDelay(pdMS_TO_TICKS(1000));
}
