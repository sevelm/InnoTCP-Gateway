#include "web_routes.hpp"

#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <Preferences.h>
#include <SPIFFS.h>
#include <WiFi.h>
#include <atomic>
#include <esp_netif.h>
#include <esp_sntp.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sys/time.h>
#include <time.h>

#include "network_manager.hpp"
#include "web_auth.hpp"

namespace {
AsyncWebServer server(80);
String uiVersion;
String deviceName = "InnoTCP-Gateway";
char bootId[9]{};
std::atomic<uint32_t> restartAt{0};
constexpr char deviceTimezone[] = "CET-1CEST,M3.5.0,M10.5.0/3";
constexpr char htmlType[] = "text/html; charset=utf-8";
constexpr char textType[] = "text/plain; charset=utf-8";

const char *const requiredUiFiles[] = {
    "/index.html", "/login.html", "/network.html", "/system.html", "/navbar.html",
    "/styles.css", "/common.js", "/login.js", "/network.js", "/system.js", "/ui_version.txt"
};

const char recoveryPage[] PROGMEM = R"HTML(
<!doctype html><html lang="de"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Web-UI wiederherstellen</title>
<style>
body{font:16px system-ui;color:#162e30;background:#eff5f5;margin:0;padding:2rem}
main{max-width:38rem;background:white;padding:1.5rem;margin:auto;border-radius:.5rem}
button,input,progress{font:inherit;margin:.5rem 0}
button{display:block;color:white;background:#12675f;border:0;border-radius:.3rem;padding:.65rem}
</style>
<main><h1>Web-UI wiederherstellen</h1>
<p>Wähle die Datei UI_InnoTCPGateway_Fw_&lt;Version&gt;.bin für dieses Gerät.</p>
<form id="recovery-form"><input id="image" type="file" accept=".bin" required>
<button>Web-UI installieren</button></form>
<progress id="progress" max="100" value="0" hidden></progress>
<p id="message" role="status"></p><form action="/logout" method="post"><button>Abmelden</button></form></main>
<script>
const form = document.getElementById("recovery-form");
const message = document.getElementById("message");
form.addEventListener("submit", event => {
    event.preventDefault();
    const file = document.getElementById("image").files[0];
    const button = form.querySelector("button");
    const progress = document.getElementById("progress");
    const upload = new XMLHttpRequest();
    upload.open("POST", "/uploadui");
    upload.setRequestHeader("Content-Type", "application/octet-stream");
    upload.setRequestHeader("X-Update-Filename", file.name);
    button.disabled = true;
    progress.hidden = false;
    progress.value = 0;
    message.textContent = "Übertragung läuft …";
    upload.upload.onprogress = event => {
        if (event.lengthComputable) progress.value = 100 * event.loaded / event.total;
    };
    upload.onerror = () => {
        message.textContent = "Verbindung unterbrochen. Der Upload kann wiederholt werden.";
        button.disabled = false;
    };
    upload.onload = () => {
        if (upload.status === 401) {
            location.assign("/login.html");
        } else if (upload.status === 200) {
            const result = JSON.parse(upload.responseText);
            message.textContent = "Image installiert. Warte auf den Neustart …";
            let tries = 0;
            const poll = setInterval(async () => {
                if (++tries >= 30) {
                    clearInterval(poll);
                    message.textContent = "Neustart noch nicht bestätigt. Bitte Seite neu laden.";
                    return;
                }
                try {
                    const state = await (await fetch("/api/health", {cache: "no-store"})).json();
                    if (state.bootId === result.bootId) return;
                    clearInterval(poll);
                    if (state.uiReady && state.uiVersion === result.version) location.assign("/");
                    else {
                        message.textContent = "Die erwartete Weboberfläche wurde nicht gefunden.";
                        button.disabled = false;
                    }
                } catch {}
            }, 2000);
        } else {
            message.textContent = upload.responseText || "Update fehlgeschlagen.";
            button.disabled = false;
        }
    };
    upload.send(file);
});
</script></html>
)HTML";

void redirect(AsyncWebServerRequest *request, const char *location) {
    auto *response = request->beginResponse(303, "text/plain", "");
    response->addHeader("Location", location);
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
}

void serveUiFile(AsyncWebServerRequest *request, const char *path, const char *type) {
    if (!webUiReady() || !SPIFFS.exists(path)) {
        request->send(404);
        return;
    }
    auto *response = request->beginResponse(SPIFFS, path, type);
    response->addHeader("Cache-Control", "no-store");
    response->addHeader("X-Content-Type-Options", "nosniff");
    request->send(response);
}

void serveProtectedPage(AsyncWebServerRequest *request, const char *path) {
    if (!hasWebSession(request)) {
        redirect(request, "/login.html");
    } else if (!webUiReady()) {
        redirect(request, "/recovery");
    } else {
        serveUiFile(request, path, htmlType);
    }
}

void writeVersions(JsonDocument &status) {
    status["bootId"] = bootId;
    status["firmwareVersion"] = FW_VERSION_MAIN;
    status["uiVersion"] = uiVersion;
    status["uiReady"] = webUiReady();
}

void sendStatus(AsyncWebServerRequest *request) {
    if (!requireWebSession(request)) {
        return;
    }
    JsonDocument status;
    writeVersions(status);
    status["deviceName"] = deviceName;

    const NetworkStatus network = getNetworkStatus();
    char ethernetAddress[16];
    char wifiAddress[16];
    JsonObject lan = status["lan"].to<JsonObject>();
    lan["linked"] = network.ethernetLinked;
    lan["address"] = esp_ip4addr_ntoa(&network.ethernetIp, ethernetAddress, sizeof(ethernetAddress));

    JsonObject wlan = status["wlan"].to<JsonObject>();
    wlan["configured"] = network.wifiConfigured;
    wlan["connected"] = network.wifiConnected;
    wlan["address"] = esp_ip4addr_ntoa(&network.wifiIp, wifiAddress, sizeof(wifiAddress));
    sendJson(request, status);
}

void sendDevice(AsyncWebServerRequest *request) {
    if (!requireWebSession(request)) {
        return;
    }

    JsonDocument status;
    status["name"] = deviceName;
    status["board"] = "Canopus ESP32";
    status["chip"] = ESP.getChipModel();
    status["chipRevision"] = ESP.getChipRevision();
    status["flashSize"] = ESP.getFlashChipSize();

    const time_t now = time(nullptr);
    struct tm local{};
    char dateTime[20]{};
    if (now >= 1704067200 && localtime_r(&now, &local) != nullptr) {
        strftime(dateTime, sizeof(dateTime), "%Y-%m-%dT%H:%M:%S", &local);
    }
    status["localTime"] = dateTime;
    sendJson(request, status);
}

void saveDeviceName(AsyncWebServerRequest *request) {
    if (!allowWebChange(request)) {
        return;
    }
    String name = formValue(request, "name");
    name.trim();
    if (name.isEmpty() || name.length() > 32) {
        request->send(400, textType, "Der Gerätename muss 1 bis 32 Bytes lang sein.");
        return;
    }
    for (unsigned int index = 0; index < name.length(); ++index) {
        const auto character = static_cast<unsigned char>(name[index]);
        if (character < 32 || character == 127) {
            request->send(400, textType, "Der Gerätename enthält ein Steuerzeichen.");
            return;
        }
    }
    Preferences preferences;
    if (!preferences.begin("gateway") || preferences.putString("device_name", name) != name.length()) {
        request->send(500, textType, "Der Gerätename konnte nicht gespeichert werden.");
        return;
    }
    deviceName = name;
    request->send(200, textType, "Gerätename gespeichert.");
}

time_t parseDeviceTime(AsyncWebServerRequest *request) {
    constexpr long long earliestTime = 1704067200;
    constexpr long long latestTime = 2145916799;
    if (request->hasParam("epoch", true)) {
        const String epoch = formValue(request, "epoch");
        char *end = nullptr;
        const long long seconds = strtoll(epoch.c_str(), &end, 10);
        return *end == '\0' && seconds >= earliestTime && seconds <= latestTime
            ? static_cast<time_t>(seconds) : 0;
    }

    String value = formValue(request, "local");
    if (value.length() == 16) {
        value += ":00";
    }
    struct tm local{};
    local.tm_isdst = -1;
    const char *end = strptime(value.c_str(), "%Y-%m-%dT%H:%M:%S", &local);
    if (end == nullptr || *end != '\0') {
        return 0;
    }
    const time_t result = mktime(&local);
    char normalized[20];
    strftime(normalized, sizeof(normalized), "%Y-%m-%dT%H:%M:%S", &local);
    return result >= earliestTime && result <= latestTime && value == normalized ? result : 0;
}

void saveDeviceTime(AsyncWebServerRequest *request) {
    if (!allowWebChange(request)) {
        return;
    }
    const time_t seconds = parseDeviceTime(request);
    if (seconds == 0) {
        request->send(400, textType, "Bitte ein gültiges Datum und eine Uhrzeit eingeben.");
        return;
    }
    const timeval newTime{seconds, 0};
    if (settimeofday(&newTime, nullptr) != 0) {
        request->send(500, textType, "Die Gerätezeit konnte nicht gesetzt werden.");
        return;
    }
    if (sntp_enabled()) {
        sntp_stop();
    }
    request->send(200, textType, "Gerätezeit gesetzt.");
}

void registerPages() {
    server.on("/", HTTP_GET, [](AsyncWebServerRequest *request) {
        serveProtectedPage(request, "/index.html");
    });
    const char *const pages[] = {"/index.html", "/network.html", "/system.html", "/navbar.html"};
    for (const char *page : pages) {
        server.on(page, HTTP_GET, [page](AsyncWebServerRequest *request) {
            serveProtectedPage(request, page);
        });
    }
    server.on("/device.html", HTTP_GET, [](AsyncWebServerRequest *request) {
        redirect(request, hasWebSession(request) ? "/system.html#device" : "/login.html");
    });
    server.on("/recovery", HTTP_GET, [](AsyncWebServerRequest *request) {
        if (!hasWebSession(request)) {
            redirect(request, "/login.html");
            return;
        }
        auto *response = request->beginResponse_P(200, htmlType, recoveryPage);
        response->addHeader("Cache-Control", "no-store");
        request->send(response);
    });

    struct Asset { const char *path; const char *type; };
    const Asset assets[] = {
        {"/styles.css", "text/css"}, {"/common.js", "application/javascript"},
        {"/login.js", "application/javascript"}, {"/network.js", "application/javascript"},
        {"/system.js", "application/javascript"}, {"/innologo.svg", "image/svg+xml"},
        {"/dashboard.png", "image/png"}, {"/computer.png", "image/png"},
        {"/interface.png", "image/png"}, {"/settings.png", "image/png"},
        {"/login_user.png", "image/png"}, {"/login_lock.png", "image/png"},
        {"/close.png", "image/png"}, {"/favicon.ico", "image/x-icon"}
    };
    for (const Asset &asset : assets) {
        server.on(asset.path, HTTP_GET, [asset](AsyncWebServerRequest *request) {
            serveUiFile(request, asset.path, asset.type);
        });
    }
}
}

void sendJson(AsyncWebServerRequest *request, const JsonDocument &document, int status) {
    String body;
    serializeJson(document, body);
    auto *response = request->beginResponse(status, "application/json", body);
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
}

String formValue(AsyncWebServerRequest *request, const char *name) {
    const AsyncWebParameter *parameter = request->getParam(name, true);
    return parameter != nullptr ? parameter->value() : String{};
}

bool sameWebOrigin(AsyncWebServerRequest *request) {
    const auto *origin = request->getHeader("Origin");
    return origin == nullptr || origin->value() == String("http://") + request->host();
}

bool allowWebChange(AsyncWebServerRequest *request) {
    if (!requireWebSession(request)) {
        return false;
    }
    if (!sameWebOrigin(request)) {
        request->send(403, textType, "Nur Anfragen von der Gateway-Oberfläche sind zulässig.");
        return false;
    }
    if (request->contentLength() > 4096) {
        request->send(413, textType, "Die Anfrage ist zu groß.");
        return false;
    }
    if (restartPending() || updateInProgress()) {
        request->send(409, textType, "Ein Update oder Neustart läuft bereits.");
        return false;
    }
    return true;
}

bool restartPending() {
    return restartAt.load() != 0;
}

void sendRestartResponse(AsyncWebServerRequest *request, const char *message, const char *nextAddress,
                         const char *version) {
    JsonDocument response;
    response["message"] = message;
    response["bootId"] = bootId;
    if (nextAddress[0] != '\0') {
        response["nextAddress"] = nextAddress;
    }
    if (version[0] != '\0') {
        response["version"] = version;
    }
    sendJson(request, response);
    const uint32_t delayUntil = millis() + 1200;
    restartAt.store(delayUntil != 0 ? delayUntil : 1);
}

bool validFirmwareVersion(const String &version) {
    constexpr char pattern[] = "V.####.##.##-###";
    if (version.length() != sizeof(pattern) - 1) {
        return false;
    }
    for (size_t index = 0; index < sizeof(pattern) - 1; ++index) {
        const char value = version[index];
        if (pattern[index] == '#' ? value < '0' || value > '9' : value != pattern[index]) {
            return false;
        }
    }
    return true;
}

bool mountWebUi() {
    uiVersion.clear();
    if (!SPIFFS.begin(false)) {
        return false;
    }
    for (const char *path : requiredUiFiles) {
        if (!SPIFFS.exists(path)) {
            return false;
        }
    }
    File version = SPIFFS.open("/ui_version.txt");
    if (!version || version.size() > 32) {
        return false;
    }
    String foundVersion = version.readStringUntil('\n');
    foundVersion.trim();
    if (!validFirmwareVersion(foundVersion)) {
        return false;
    }
    uiVersion = foundVersion;
    return true;
}

void unmountWebUi() {
    uiVersion.clear();
    SPIFFS.end();
}

bool webUiReady() {
    return !uiVersion.isEmpty();
}

const String &webUiVersion() {
    return uiVersion;
}

void A_Task_Web(void *) {
    snprintf(bootId, sizeof(bootId), "%08lx", static_cast<unsigned long>(esp_random()));
    Preferences preferences;
    if (preferences.begin("gateway", true)) {
        if (preferences.isKey("device_name")) {
            deviceName = preferences.getString("device_name", "InnoTCP-Gateway");
        }
        preferences.end();
    }
    configTzTime(deviceTimezone, "pool.ntp.org", "time.cloudflare.com");

    if (mountWebUi()) {
        Serial.printf("Web-UI %s\n", uiVersion.c_str());
    } else {
        Serial.println("Web-UI fehlt oder ist veraltet. Wiederherstellung unter /recovery.");
    }

    registerAuthRoutes(server);
    registerPages();
    registerNetworkRoutes(server);
    registerOtaRoutes(server);

    server.on("/api/status", HTTP_GET, sendStatus);
    server.on("/api/health", HTTP_GET, [](AsyncWebServerRequest *request) {
        JsonDocument status;
        writeVersions(status);
        sendJson(request, status);
    });
    server.on("/api/device", HTTP_GET, sendDevice);
    server.on("/api/device/name", HTTP_POST, saveDeviceName);
    server.on("/api/device/time", HTTP_POST, saveDeviceTime);
    server.on("/api/device/reboot", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (allowWebChange(request)) {
            sendRestartResponse(request, "Gerät wird neu gestartet.");
        }
    });
    server.begin();

    while (true) {
        const uint32_t target = restartAt.load();
        if (target != 0 && static_cast<int32_t>(millis() - target) >= 0) {
            esp_restart();
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
