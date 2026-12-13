#pragma once

#include <ArduinoJson.h>
#include <WString.h>

class AsyncWebServer;
class AsyncWebServerRequest;

void A_Task_Web(void *parameter);
void sendJson(AsyncWebServerRequest *request, const JsonDocument &document, int status = 200);
bool allowWebChange(AsyncWebServerRequest *request);
bool sameWebOrigin(AsyncWebServerRequest *request);
String formValue(AsyncWebServerRequest *request, const char *name);
void sendRestartResponse(AsyncWebServerRequest *request, const char *message,
                         const char *nextAddress = "", const char *version = "");
bool restartPending();
bool validFirmwareVersion(const String &version);

void registerNetworkRoutes(AsyncWebServer &server);
void registerModbusRoutes(AsyncWebServer &server);
void registerOtaRoutes(AsyncWebServer &server);
bool updateInProgress();
bool mountWebUi();
void unmountWebUi();
bool webUiReady();
const String &webUiVersion();
