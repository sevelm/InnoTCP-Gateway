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

1. Canopus-Board per USB-C mit dem PC verbinden. Für die Einrichtung ist entweder ein LAN-Kabel zum Hausnetz oder der eigene Access Point möglich.
2. Unter **PlatformIO → Project Tasks → canopus** zuerst **Upload** und danach **Upload Filesystem Image** ausführen. Upload und Monitor verwenden COM5 bei 115200 Baud.
3. Ab Werk bezieht das Gateway seine LAN-Adresse per DHCP und startet zusätzlich das offene WLAN **InnoTCP-Gateway**. Direkt mit diesem WLAN verbunden ist die Weboberfläche unter [http://10.10.10.11/](http://10.10.10.11/) erreichbar. Die Adressen zeigt der FreeRTOS-LowTask alle drei Sekunden im seriellen Monitor an.
4. Die Erstanmeldung an der Weboberfläche erfolgt als **admin** mit dem Passwort **admin**. Das Passwort lässt sich unter **System → Device → Web Login** ändern.

Unter **Network → WiFi Access Point** schaltet **Always ON** das eigene WLAN ein und aus. **Use Password** aktiviert bei Bedarf ein WLAN-Passwort. Das eigene WLAN dient der Bedienung des Gateways. Einstellungen aus einer früheren Firmware gelten auch nach dem Update, einschließlich eines bereits abgeschalteten Access Points.

Der LAN8720A verwendet GPIO14 als Enable und PHY-Adresse 1. Für den Test am PC versorgt USB-C das Board. [https://github.com/NamNamIoT/ModQ](https://github.com/NamNamIoT/ModQ)

## Weboberfläche

- **Home** ist für Modbus vorgesehen.
- **Network** bietet DHCP und statische IPv4-Einstellungen für LAN und WLAN, eine WLAN-Suche, den Access Point und die WLAN-Ethernet-Bridge. Änderungen werden im Gerätespeicher abgelegt und nach dem Neustart angewendet.
- **System** zeigt installierte und veröffentlichte Versionsstände. Firmware und Web-UI haben jeweils einen eigenen Dateiupload mit Fortschritt und anschließender Neustartprüfung.
- **Device** unter **System** führt zu Gerätename, Webpasswort, Gerätezeit, Hardwareinformationen und Neustart. Die Zeit synchronisiert sich beim Start per NTP. Für den laufenden Betrieb kann die Zeit auch manuell oder vom PC übernommen werden.

Beim ersten Start kann WLAN zusätzlich aus einer lokalen Kopie von `include/wifi_config.example.hpp` als `include/wifi_config.local.hpp` vorbelegt werden. Mit dem ersten Speichern über die Weboberfläche wird die Netzwerkkonfiguration im ESP gespeichert. Die lokale Headerdatei ist von Git ausgenommen.

## LAN-Geräte über das Haus-WLAN verbinden

1. Unter **Network → WiFi Connection** das Haus-WLAN auswählen, die Zugangsdaten eintragen und **Save** drücken. Das Gateway erhält eine eigene Adresse per DHCP. Für eine feste Adresse hier **Static IP** einschalten.
2. Sobald **Connected** und eine IPv4-Adresse angezeigt werden, die Weboberfläche über diese Adresse oder das eigene Gateway-WLAN öffnen. Das LAN-Kabel zum Hausnetz abziehen.
3. Unter **WiFi to Ethernet Bridge** den Schalter **Enable Bridge** einschalten und speichern. Nach dem Neustart den Miniserver oder einen separaten Switch mit den gewünschten Endgeräten an RJ45 anschließen. Dieser Switch darf keine zweite Verbindung zum Hausnetz haben.
4. **Active** zeigt die laufende Weiterleitung an. Der Hausrouter vergibt die DHCP-Adressen der angeschlossenen Geräte. Die Anzeige **Learned IPv4 clients** zählt gelernte Adressen. Zum Prüfen die einzelnen Geräte vom Hausnetz aus aufrufen und den Miniserver in Loxone Config suchen.

Im Bridge-Modus behält das Gateway seine eigene WLAN-IP. Der Ethernet-Port arbeitet ohne eigene IP und ohne DHCP-Server. Die IPv4-Pseudo-Bridge merkt sich bis zu 16 Zuordnungen von IP- zu MAC-Adressen und leitet ARP, DHCP, IPv4-Broadcasts und Multicast weiter. Die automatische Gerätesuche hängt auch von den Broadcast- und Multicast-Einstellungen des Haus-WLANs ab. IPv6 und VLAN-Tags unterstützt die Bridge derzeit nicht.

Bei **Blocked** die Verbindung zum Haus-LAN entfernen und das Kabel am Gateway kurz abziehen. Beim nächsten Link prüft das Gateway den Anschluss erneut. Wird die Bridge oder **Enable WiFi** abgeschaltet, gelten nach dem Neustart wieder die gespeicherten Ethernet-Einstellungen.

## Updates über das Netzwerk

1. Unter **System** die Datei für Firmware oder Web-UI auswählen. Die Dateinamen beginnen mit `MAIN_InnoTCPGateway_Fw_` oder `UI_InnoTCPGateway_Fw_`.
2. **Update** bestätigen. Die Anzeige verfolgt die Übertragung und prüft nach dem Neustart die erwartete Version.
3. Wenn sich die Weboberfläche wegen eines fehlenden oder beschädigten SPIFFS-Abbilds nicht öffnen lässt, am Gateway den Pfad `/recovery` öffnen und das Web-UI-Abbild nach der Anmeldung erneut einspielen.

Für den Wechsel von der alten Statusseite auf diese Weboberfläche die Firmware und das neue Web-UI-Abbild zusammen einspielen. Der Download-Bereich liest die Versionen aus den Dateien des aktuellen GitHub-Releases. Ein Release enthält die beiden versionierten BIN-Dateien mit ihren Originalnamen. Vor einem Release lassen sich die lokal gebauten Dateien aus `build/` direkt verwenden. [https://github.com/sevelm/InnoTCP-Gateway/releases](https://github.com/sevelm/InnoTCP-Gateway/releases)

Die Weboberfläche verwendet HTTP im lokalen Netz. Geräteeinstellungen und Anmeldedaten liegen auf dem Board. Quellcode, Projektdateien und UI-Assets werden versioniert, lokale Hardwareunterlagen, Zugangsdaten und Build-Zwischendateien bleiben im Arbeitsordner.
