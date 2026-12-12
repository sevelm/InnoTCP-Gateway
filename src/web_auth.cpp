#include "web_auth.hpp"

#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <Preferences.h>
#include <SPIFFS.h>
#include <esp_system.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>

#include "web_routes.hpp"

namespace {
constexpr char cookieName[] = "ITGSESSION";
constexpr char cookiePrefix[] = "ITGSESSION=";
constexpr char username[] = "admin";
constexpr uint32_t sessionLifetime = 12UL * 60 * 60 * 1000;
constexpr size_t tokenLength = 32;

struct Session {
    char token[tokenLength + 1]{};
    uint32_t issuedAt = 0;
};

struct PasswordRecord {
    uint8_t salt[16];
    uint8_t digest[32];
};

Session sessions[6];
PasswordRecord passwordRecord{};
bool hasCustomPassword = false;
unsigned int failedLogins = 0;
uint32_t blockedUntil = 0;

const char fallbackLogin[] PROGMEM = R"HTML(
<!doctype html><html lang="de"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>InnoTCP-Gateway Anmeldung</title>
<style>
body{font:16px system-ui;background:#163639;display:grid;place-items:center;min-height:100vh;margin:0}
main{width:min(360px,calc(100% - 3rem));background:#fff;padding:1.5rem;border-radius:.5rem}
input,button{box-sizing:border-box;display:block;width:100%;margin:.5rem 0;padding:.6rem;font:inherit}
button{color:white;background:#12675f;border:0;border-radius:.3rem}
</style>
<main><h1>InnoTCP-Gateway</h1><p>Für die Anmeldung zur Web-UI-Wiederherstellung.</p>
<p id="error" role="alert" hidden>Anmeldung fehlgeschlagen. Bitte erneut versuchen.</p>
<form method="post" action="/login">
<label>Benutzername<input name="username" value="admin" required autocomplete="username"></label>
<label>Passwort<input name="password" type="password" required autocomplete="current-password"></label>
<button>Anmelden</button></form></main>
<script>document.getElementById('error').hidden = !location.search;</script></html>
)HTML";

bool deriveDigest(const String &password, const uint8_t *salt, size_t saltLength, uint8_t *digest) {
    mbedtls_md_context_t context;
    mbedtls_md_init(&context);
    const auto *algorithm = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    const bool success =
        mbedtls_md_setup(&context, algorithm, 1) == 0 &&
        mbedtls_pkcs5_pbkdf2_hmac(&context,
                                 reinterpret_cast<const unsigned char *>(password.c_str()),
                                 password.length(), salt, saltLength, 12000, 32, digest) == 0;
    mbedtls_md_free(&context);
    return success;
}

bool checkPassword(const String &password) {
    if (!hasCustomPassword) {
        return password == "admin";
    }
    uint8_t digest[32];
    if (!deriveDigest(password, passwordRecord.salt, sizeof(passwordRecord.salt), digest)) {
        return false;
    }
    uint8_t difference = 0;
    for (size_t index = 0; index < sizeof(digest); ++index) {
        difference |= digest[index] ^ passwordRecord.digest[index];
    }
    return difference == 0;
}

String cookieToken(AsyncWebServerRequest *request) {
    const auto *header = request->getHeader("Cookie");
    if (header != nullptr) {
        const String &cookies = header->value();
        for (unsigned int start = 0; start < cookies.length();) {
            int end = cookies.indexOf(';', start);
            if (end < 0) {
                end = cookies.length();
            }
            String pair = cookies.substring(start, end);
            pair.trim();
            if (pair.startsWith(cookiePrefix)) {
                return pair.substring(sizeof(cookiePrefix) - 1);
            }
            start = end + 1;
        }
    }
    return {};
}

bool sessionActive(const Session &session, uint32_t now) {
    return session.token[0] != '\0' && now - session.issuedAt < sessionLifetime;
}

Session *findSession(AsyncWebServerRequest *request) {
    const String token = cookieToken(request);
    if (token.length() != tokenLength) {
        return nullptr;
    }
    const uint32_t now = millis();
    for (auto &session : sessions) {
        if (sessionActive(session, now) && token == session.token) {
            return &session;
        }
    }
    return nullptr;
}

const char *createSession() {
    const uint32_t now = millis();
    Session *slot = &sessions[0];
    for (auto &session : sessions) {
        if (!sessionActive(session, now)) {
            slot = &session;
            break;
        }
        if (now - session.issuedAt > now - slot->issuedAt) {
            slot = &session;
        }
    }

    uint8_t bytes[tokenLength / 2];
    esp_fill_random(bytes, sizeof(bytes));
    const char digits[] = "0123456789abcdef";
    for (size_t index = 0; index < sizeof(bytes); ++index) {
        slot->token[index * 2] = digits[bytes[index] >> 4];
        slot->token[index * 2 + 1] = digits[bytes[index] & 15];
    }
    slot->token[tokenLength] = '\0';
    slot->issuedAt = now;
    return slot->token;
}

void redirect(AsyncWebServerRequest *request, const char *location, const char *cookie = nullptr) {
    auto *response = request->beginResponse(303, "text/plain", "");
    response->addHeader("Location", location);
    response->addHeader("Cache-Control", "no-store");
    if (cookie != nullptr) {
        response->addHeader("Set-Cookie", cookie);
    }
    request->send(response);
}

void showLogin(AsyncWebServerRequest *request) {
    if (hasWebSession(request)) {
        redirect(request, "/");
        return;
    }
    auto *response = webUiReady()
        ? request->beginResponse(SPIFFS, "/login.html", "text/html; charset=utf-8")
        : request->beginResponse_P(200, "text/html; charset=utf-8", fallbackLogin);
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
}

void handleLogin(AsyncWebServerRequest *request) {
    const uint32_t now = millis();
    if (!sameWebOrigin(request) || request->contentLength() > 1024) {
        request->send(400, "text/plain", "Ungültige Anmeldung.");
        return;
    }
    if (blockedUntil != 0 && static_cast<int32_t>(blockedUntil - now) > 0) {
        redirect(request, "/login.html?error=wait");
        return;
    }
    const String password = formValue(request, "password");
    if (formValue(request, "username") != username || password.isEmpty() ||
        password.length() > 32 || !checkPassword(password)) {
        if (++failedLogins >= 5) {
            blockedUntil = now + 15000;
            failedLogins = 0;
        }
        redirect(request, "/login.html?error=credentials");
        return;
    }

    failedLogins = 0;
    blockedUntil = 0;
    const String cookie = String(cookieName) + "=" + createSession() +
                          "; Path=/; HttpOnly; SameSite=Strict; Max-Age=43200";
    redirect(request, "/", cookie.c_str());
}

void handlePasswordChange(AsyncWebServerRequest *request) {
    if (!allowWebChange(request)) {
        return;
    }

    const String password = formValue(request, "password");
    if (password.length() < 8 || password.length() > 32 ||
        password != formValue(request, "confirm")) {
        request->send(400, "text/plain; charset=utf-8",
                      "Die Passwörter müssen übereinstimmen und 8 bis 32 Bytes lang sein.");
        return;
    }

    PasswordRecord replacement{};
    esp_fill_random(replacement.salt, sizeof(replacement.salt));
    Preferences preferences;
    if (!deriveDigest(password, replacement.salt, sizeof(replacement.salt), replacement.digest) ||
        !preferences.begin("gateway") ||
        preferences.putBytes("webpass_v1", &replacement, sizeof(replacement)) != sizeof(replacement)) {
        request->send(500, "text/plain; charset=utf-8", "Das Passwort konnte nicht gespeichert werden.");
        return;
    }

    passwordRecord = replacement;
    hasCustomPassword = true;
    for (auto &session : sessions) {
        session = {};
    }
    auto *response = request->beginResponse(200, "text/plain; charset=utf-8",
                                             "Passwort gespeichert. Bitte erneut anmelden.");
    response->addHeader("Set-Cookie", "ITGSESSION=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
}
}

bool hasWebSession(AsyncWebServerRequest *request) {
    return findSession(request) != nullptr;
}

bool requireWebSession(AsyncWebServerRequest *request) {
    if (hasWebSession(request)) {
        return true;
    }
    request->send(401, "text/plain; charset=utf-8", "Anmeldung erforderlich.");
    return false;
}

void registerAuthRoutes(AsyncWebServer &server) {
    Preferences preferences;
    if (preferences.begin("gateway", true) && preferences.isKey("webpass_v1")) {
        hasCustomPassword =
            preferences.getBytesLength("webpass_v1") == sizeof(passwordRecord) &&
            preferences.getBytes("webpass_v1", &passwordRecord, sizeof(passwordRecord)) == sizeof(passwordRecord);
    }

    server.on("/login.html", HTTP_GET, showLogin);
    server.on("/login", HTTP_POST, handleLogin);
    server.on("/logout", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!sameWebOrigin(request)) {
            request->send(403);
            return;
        }
        if (Session *session = findSession(request)) {
            *session = {};
        }
        redirect(request, "/login.html", "ITGSESSION=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
    });
    server.on("/api/device/password", HTTP_POST, handlePasswordChange);
}
