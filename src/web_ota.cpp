#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <Update.h>
#include <cstdlib>
#include <esp_ota_ops.h>
#include <esp_partition.h>

#include "web_auth.hpp"
#include "web_routes.hpp"

namespace {
struct UploadResult {
    int status;
    const char *message;
    size_t written;
};

AsyncWebServerRequest *uploadOwner = nullptr;
bool writingUi = false;
String expectedVersion;

void releaseUpload(AsyncWebServerRequest *request) {
    if (uploadOwner != request) {
        return;
    }
    if (Update.isRunning()) {
        Update.abort();
    }
    if (writingUi) {
        mountWebUi();
    }
    uploadOwner = nullptr;
    writingUi = false;
    expectedVersion.clear();
}

void startUpload(AsyncWebServerRequest *request, uint8_t *data, size_t total, bool ui) {
    auto *result = static_cast<UploadResult *>(calloc(1, sizeof(UploadResult)));
    if (result == nullptr) {
        return;
    }
    request->_tempObject = result;

    if (!hasWebSession(request)) {
        *result = {401, "Anmeldung erforderlich.", 0};
        return;
    }
    if (!sameWebOrigin(request)) {
        *result = {403, "Ungültige Herkunft der Update-Anfrage.", 0};
        return;
    }
    if (restartPending() || updateInProgress()) {
        *result = {409, "Ein Update oder Neustart läuft bereits.", 0};
        return;
    }

    const auto *header = request->getHeader("X-Update-Filename");
    const String filename = header != nullptr ? header->value() : String{};
    const String prefix = ui ? "UI_InnoTCPGateway_Fw_" : "MAIN_InnoTCPGateway_Fw_";
    if (request->contentType() != "application/octet-stream" ||
        !filename.startsWith(prefix) || !filename.endsWith(".bin") ||
        filename.length() <= prefix.length() + 4) {
        *result = {400, "Bitte ein passendes InnoTCP-Gateway-Abbild auswählen.", 0};
        return;
    }

    String version = filename.substring(prefix.length(), filename.length() - 4);
    if (!validFirmwareVersion(version)) {
        *result = {400, "Ungültiger Versionsname im Dateinamen.", 0};
        return;
    }

    const esp_partition_t *partition = ui
        ? esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "spiffs")
        : esp_ota_get_next_update_partition(nullptr);
    if (partition == nullptr || total == 0 || total != request->contentLength() ||
        total > partition->size || (ui && total != partition->size) ||
        (!ui && data[0] != ESP_IMAGE_HEADER_MAGIC)) {
        *result = {400, "Das Abbild passt nicht zur Zielpartition oder zum Update-Typ.", 0};
        return;
    }

    if (!Update.begin(total, ui ? U_SPIFFS : U_FLASH)) {
        Serial.printf("Update.begin: %s\n", Update.errorString());
        *result = {500, "Der Flash-Vorgang konnte nicht gestartet werden.", 0};
        return;
    }

    uploadOwner = request;
    writingUi = ui;
    expectedVersion = version;
    if (writingUi) {
        unmountWebUi();
    }
    request->onDisconnect([request]() { releaseUpload(request); });
}

void writeUpload(AsyncWebServerRequest *request, uint8_t *data,
                 size_t length, size_t index, size_t total, bool ui) {
    if (index == 0 && length != 0 && request->_tempObject == nullptr) {
        startUpload(request, data, total, ui);
    }
    auto *result = static_cast<UploadResult *>(request->_tempObject);
    if (uploadOwner != request || result == nullptr || result->status != 0) {
        return;
    }
    if (index != result->written || index > total || length > total - index ||
        Update.write(data, length) != length) {
        Serial.printf("Update.write: %s\n", Update.errorString());
        *result = {500, "Fehler beim Schreiben des Abbilds. Bitte den Upload wiederholen.", 0};
        releaseUpload(request);
        return;
    }
    result->written += length;
}

void finishUpload(AsyncWebServerRequest *request, bool ui) {
    constexpr char textType[] = "text/plain; charset=utf-8";
    const auto *result = static_cast<const UploadResult *>(request->_tempObject);
    if (result == nullptr) {
        request->send(400, textType, "Es wurde kein Abbild übertragen.");
        return;
    }
    if (result->status != 0) {
        request->send(result->status, textType, result->message);
        return;
    }
    if (uploadOwner != request || result->written != request->contentLength() || !Update.end()) {
        Serial.printf("Update.end: %s\n", Update.errorString());
        releaseUpload(request);
        request->send(500, textType, "Das Update konnte nicht abgeschlossen werden.");
        return;
    }

    const String installedVersion = expectedVersion;
    releaseUpload(request);
    if (ui && webUiVersion() != installedVersion) {
        unmountWebUi();
        request->send(422, textType, "Das SPIFFS-Abbild ist unvollständig oder hat eine andere Version. Bitte /recovery öffnen.");
        return;
    }

    Serial.printf("%s %s installiert. Neustart folgt.\n", ui ? "Web-UI" : "Firmware",
                  installedVersion.c_str());
    sendRestartResponse(request, "Abbild installiert. Das Gateway startet neu.", "", installedVersion.c_str());
}
}

bool updateInProgress() {
    return uploadOwner != nullptr;
}

void registerOtaRoutes(AsyncWebServer &server) {
    server.on("/uploadfw", HTTP_POST,
              [](AsyncWebServerRequest *request) { finishUpload(request, false); },
              nullptr,
              [](AsyncWebServerRequest *request, uint8_t *data, size_t length, size_t index, size_t total) {
                  writeUpload(request, data, length, index, total, false);
              });
    server.on("/uploadui", HTTP_POST,
              [](AsyncWebServerRequest *request) { finishUpload(request, true); },
              nullptr,
              [](AsyncWebServerRequest *request, uint8_t *data, size_t length, size_t index, size_t total) {
                  writeUpload(request, data, length, index, total, true);
              });
}
