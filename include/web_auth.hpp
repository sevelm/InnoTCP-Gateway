#pragma once

class AsyncWebServer;
class AsyncWebServerRequest;

void registerAuthRoutes(AsyncWebServer &server);
bool hasWebSession(AsyncWebServerRequest *request);
bool requireWebSession(AsyncWebServerRequest *request);
