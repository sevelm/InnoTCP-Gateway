# InnoTCP-Gateway

PlatformIO-Projekt für das Canopus-Board mit ESP32-WROOM-32 und 4 MB Flash. Der Aufbau orientiert sich an InnoChargeLC. Die Weboberfläche hat eine eigene Anmeldung, seitliche Navigation und getrennte Aktualisierungen für Hauptfirmware und Web-UI. Die Home-Seite ist für den späteren Modbus-Bereich frei.

## Projekt öffnen und bauen

In VS Code den Projektordner oder [InnoTCP-Gateway.code-workspace](src/InnoTCP-Gateway.code-workspace) öffnen. Die PlatformIO-Umgebung heißt `canopus` und verwendet `espressif32@6.6.0` mit dem Arduino-Framework. `Strg+Umschalt+B` startet **Alles bauen**.

| Ziel | PlatformIO-Aufgabe | Ausgabe in `build/` |
| --- | --- | --- |
| Hauptfirmware | Build Firmware | `MAIN_InnoTCPGateway_Fw_<Version>.bin` |
| Weboberfläche | Build Web-UI | `UI_InnoTCPGateway_Fw_<Version>.bin` |

`VersionMain.txt` und `VersionUi.txt` bestimmen die Versionen und Namen der erzeugten Dateien. Firmware und SPIFFS-Image können separat aktualisiert werden.

## Erstinbetriebnahme

1. Canopus-Board per USB-C mit dem PC und per LAN mit dem Netzwerk verbinden.
2. Unter **PlatformIO → Project Tasks → canopus** zuerst **Upload** und danach **Upload Filesystem Image** ausführen. Upload und Monitor verwenden COM5 bei 115200 Baud.
3. **Monitor** öffnen. Der FreeRTOS-LowTask meldet die LAN- und WLAN-Adresse alle drei Sekunden. LAN verwendet beim ersten Start DHCP.
4. Die angezeigte IP im Browser öffnen. Die Erstanmeldung erfolgt als **admin** mit dem Passwort **admin**. Das Passwort lässt sich unter **Device → Webanmeldung** ändern.

Der LAN8720A verwendet GPIO14 als Enable und PHY-Adresse 1. Für den Test am PC versorgt USB-C das Board. [https://github.com/NamNamIoT/ModQ](https://github.com/NamNamIoT/ModQ)

## Weboberfläche

- **Home** ist für Modbus vorgesehen.
- **Netzwerk** bietet DHCP und statische IPv4-Einstellungen für LAN und WLAN, eine WLAN-Suche sowie einen optionalen passwortgeschützten Access Point. Änderungen werden im Gerätespeicher abgelegt und nach dem Neustart angewendet. Bei einem Wechsel der IP zeigt der serielle Monitor die neue Adresse an.
- **System** zeigt installierte und veröffentlichte Versionsstände. Firmware und Web-UI haben jeweils einen eigenen Dateiupload mit Fortschritt und anschließender Neustartprüfung.
- **Device** führt zu Gerätename, Webpasswort, Gerätezeit, Hardwareinformationen und Neustart. Die Zeit synchronisiert sich beim Start per NTP. Für den laufenden Betrieb kann die Zeit auch manuell oder vom PC übernommen werden.

Beim ersten Start kann WLAN zusätzlich aus einer lokalen Kopie von `include/wifi_config.example.hpp` als `include/wifi_config.local.hpp` vorbelegt werden. Mit dem ersten Speichern über die Weboberfläche wird die Netzwerkkonfiguration im ESP gespeichert. Die lokale Headerdatei ist von Git ausgenommen.

## Updates über das Netzwerk

1. Unter **System** die Datei für Firmware oder Web-UI auswählen. Die Dateinamen beginnen mit `MAIN_InnoTCPGateway_Fw_` oder `UI_InnoTCPGateway_Fw_`.
2. **Update** bestätigen. Die Anzeige verfolgt die Übertragung und prüft nach dem Neustart die erwartete Version.
3. Wenn sich die Weboberfläche wegen eines fehlenden oder beschädigten SPIFFS-Abbilds nicht öffnen lässt, am Gateway den Pfad `/recovery` öffnen und das Web-UI-Abbild nach der Anmeldung erneut einspielen.

Für den Wechsel von der alten Statusseite auf diese Weboberfläche die Firmware und das neue Web-UI-Abbild zusammen einspielen. Der Download-Bereich liest die Versionen aus den Dateien des aktuellen GitHub-Releases. Ein Release enthält die beiden versionierten BIN-Dateien mit ihren Originalnamen. Vor einem Release lassen sich die lokal gebauten Dateien aus `build/` direkt verwenden. [https://github.com/sevelm/InnoTCP-Gateway/releases](https://github.com/sevelm/InnoTCP-Gateway/releases)

Die Weboberfläche verwendet HTTP im lokalen Netz. Geräteeinstellungen und Anmeldedaten liegen auf dem Board. Quellcode, Projektdateien und UI-Assets werden versioniert, lokale Hardwareunterlagen, Zugangsdaten und Build-Zwischendateien bleiben im Arbeitsordner.
