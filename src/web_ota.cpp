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
        *result = {401, "Login required.", 0};
        return;
    }
    if (!sameWebOrigin(request)) {
        *result = {403, "Invalid update request origin.", 0};
        return;
    }
    if (restartPending() || updateInProgress()) {
        *result = {409, "An update or restart is already in progress.", 0};
        return;
    }

    const auto *header = request->getHeader("X-Update-Filename");
    const String filename = header != nullptr ? header->value() : String{};
    const String prefix = ui ? "UI_InnoTCPGateway_Fw_" : "MAIN_InnoTCPGateway_Fw_";
    if (request->contentType() != "application/octet-stream" ||
        !filename.startsWith(prefix) || !filename.endsWith(".bin") ||
        filename.length() <= prefix.length() + 4) {
        *result = {400, "Select a matching InnoTCP-Gateway image.", 0};
        return;
    }

    String version = filename.substring(prefix.length(), filename.length() - 4);
    if (!validFirmwareVersion(version)) {
        *result = {400, "Invalid version in the filename.", 0};
        return;
    }

    const esp_partition_t *partition = ui
        ? esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "spiffs")
        : esp_ota_get_next_update_partition(nullptr);
    if (partition == nullptr || total == 0 || total != request->contentLength() ||
        total > partition->size || (ui && total != partition->size) ||
        (!ui && data[0] != ESP_IMAGE_HEADER_MAGIC)) {
        *result = {400, "The image does not match the target partition or update type.", 0};
        return;
    }

    if (!Update.begin(total, ui ? U_SPIFFS : U_FLASH)) {
        Serial.printf("Update.begin: %s\n", Update.errorString());
        *result = {500, "The flash operation could not be started.", 0};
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
        *result = {500, "The image could not be written. Retry the upload.", 0};
        releaseUpload(request);
        return;
    }
    result->written += length;
}

void finishUpload(AsyncWebServerRequest *request, bool ui) {
    constexpr char textType[] = "text/plain; charset=utf-8";
    const auto *result = static_cast<const UploadResult *>(request->_tempObject);
    if (result == nullptr) {
        request->send(400, textType, "No image was uploaded.");
        return;
    }
    if (result->status != 0) {
        request->send(result->status, textType, result->message);
        return;
    }
    if (uploadOwner != request || result->written != request->contentLength() || !Update.end()) {
        Serial.printf("Update.end: %s\n", Update.errorString());
        releaseUpload(request);
        request->send(500, textType, "The update could not be completed.");
        return;
    }

    const String installedVersion = expectedVersion;
    releaseUpload(request);
    if (ui && webUiVersion() != installedVersion) {
        unmountWebUi();
        request->send(422, textType, "The SPIFFS image is incomplete or has a different version. Open /recovery to retry.");
        return;
    }

    Serial.printf("%s %s installed. Restarting.\n", ui ? "Web-UI" : "Firmware",
                  installedVersion.c_str());
    sendRestartResponse(request, "Image installed. The gateway is restarting.", "", installedVersion.c_str());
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
