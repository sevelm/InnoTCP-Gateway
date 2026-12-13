# InnoTCP-Gateway

PlatformIO-Projekt für das Canopus-Board mit ESP32-WROOM-32 und 4 MB Flash. Der Aufbau orientiert sich an InnoChargeLC. Das Gateway verbindet Modbus TCP und Modbus RTU in beiden Richtungen. Die Weboberfläche hat eine eigene Anmeldung, seitliche Navigation und getrennte Aktualisierungen für Hauptfirmware und Web-UI.

## Projekt öffnen und bauen

In VS Code den Projektordner oder [InnoTCP-Gateway.code-workspace](src/InnoTCP-Gateway.code-workspace) öffnen. Die PlatformIO-Umgebung heißt `canopus` und verwendet `espressif32@6.6.0` mit dem Arduino-Framework. `Strg+Umschalt+B` startet **Alles bauen**.

| Ziel | PlatformIO-Aufgabe | Ausgabe in `build/` |
| --- | --- | --- |
| Hauptfirmware | Build Firmware | `MAIN_InnoTCPGateway_Fw_<Version>.bin` |
| Weboberfläche | Build Web-UI | `UI_InnoTCPGateway_Fw_<Version>.bin` |

`VersionMain.txt` und `VersionUi.txt` bestimmen die Versionen und Namen der erzeugten Dateien. Firmware und SPIFFS-Image können separat aktualisiert werden. Ist `include/wifi_config.local.hpp` vorhanden, exportiert PlatformIO die Hauptfirmware wegen der möglichen WLAN-Zugangsdaten nur nach `build/local/`. Git ignoriert diesen Unterordner.

## Erstinbetriebnahme

1. Canopus-Board per USB-C mit dem PC verbinden. Für die Einrichtung ist entweder ein LAN-Kabel zum Hausnetz oder der eigene Access Point möglich.
2. Unter **PlatformIO → Project Tasks → canopus** zuerst **Upload** und danach **Upload Filesystem Image** ausführen. Upload und Monitor verwenden COM5 bei 115200 Baud.
3. Ab Werk bezieht das Gateway seine LAN-Adresse per DHCP und startet zusätzlich das offene WLAN **InnoTCP-Gateway**. Direkt mit diesem WLAN verbunden ist die Weboberfläche unter [http://10.10.10.11/](http://10.10.10.11/) erreichbar. Die Adressen zeigt der FreeRTOS-LowTask alle drei Sekunden im seriellen Monitor an.
4. Die Erstanmeldung an der Weboberfläche erfolgt als **admin** mit dem Passwort **admin**. Das Passwort lässt sich unter **System → Device → Web Login** ändern.

Unter **Network → WiFi Access Point** schaltet **Always ON** das eigene WLAN ein und aus. **Use Password** aktiviert bei Bedarf ein WLAN-Passwort. Das eigene WLAN dient der Bedienung des Gateways.

Beim ersten Wechsel von einer älteren Firmware auf `V.2026.12.13-002` oder neuer schaltet das Gateway den Access Point mit dem Namen `InnoTCP-Gateway` und leerem Passwort einmalig ein. Ältere Versionen speicherten auch bei reinen LAN-Änderungen den damaligen Standardwert **OFF**. Wer den Access Point abschalten möchte, kann danach **Always ON** ausschalten und **Save** drücken. Diese Auswahl gilt auch nach weiteren Neustarts und Updates.

Der LAN8720A verwendet GPIO14 als Enable und PHY-Adresse 1. Für den Test am PC versorgt USB-C das Board. [https://github.com/NamNamIoT/ModQ](https://github.com/NamNamIoT/ModQ)

## Weboberfläche

- **Home** enthält die Modbus-Konfiguration, Testaufträge, Teilnehmersuche und den Telegrammmonitor.
- **Network** bietet DHCP und statische IPv4-Einstellungen für LAN und WLAN, eine WLAN-Suche, den Access Point und die WLAN-Ethernet-Bridge. Änderungen werden im Gerätespeicher abgelegt und nach dem Neustart angewendet.
- **System** zeigt installierte und veröffentlichte Versionsstände. Firmware und Web-UI haben jeweils einen eigenen Dateiupload mit Fortschritt und anschließender Neustartprüfung.
- **Device** unter **System** führt zu Gerätename, Webpasswort, Gerätezeit, Hardwareinformationen und Neustart. Die Zeit synchronisiert sich beim Start per NTP. Für den laufenden Betrieb kann die Zeit auch manuell oder vom PC übernommen werden.

Beim ersten Start kann WLAN zusätzlich aus einer lokalen Kopie von `include/wifi_config.example.hpp` als `include/wifi_config.local.hpp` vorbelegt werden. Mit dem ersten Speichern über die Weboberfläche wird die Netzwerkkonfiguration im ESP gespeichert. Die lokale Headerdatei ist von Git ausgenommen.

## Modbus auf der Home-Seite

**Home → Gateway settings** zeigt die Einstellungen für Modbus TCP und RS485. **Save & restart** speichert sie im Flash und startet das Gateway neu. **Load defaults** lädt die Vorgaben in das Formular. Netzwerk und Webanmeldung bleiben unverändert.

| Einstellung | Werkseinstellung |
| --- | --- |
| Richtung | PLC TCP master → Gateway → RTU slave |
| TCP-Port | 502 |
| RS485 | 19200 Baud, 8 Datenbits, keine Parität, automatische Stoppbits |
| Antwortzeit | 200 ms |
| Pause zwischen Telegrammen | 1 (3,5 Zeichen, mindestens 2 ms) |
| Weiterleitung und Gateway-Fehlerantworten | Aktiv |

- **TCP → RTU** akzeptiert bis zu vier TCP-Clients über LAN oder Heim-WLAN. Im Ethernet-Bridge-Modus gilt die WLAN-Adresse des Gateways. Die Unit-ID wählt den Teilnehmer auf RS485. Jeder Teilnehmer braucht eine eigene Adresse und alle müssen dieselben seriellen Einstellungen verwenden. Auf dem Bus darf nur ein Master senden. Der FreeRTOS-Task `A_Task_MB` führt die Aufträge der Reihe nach aus. Als Timeout im Miniserver die Antwortzeit des langsamsten Teilnehmers und die Wartezeit für andere Aufträge berücksichtigen.
- **RTU → TCP** beantwortet nur die konfigurierte RTU-Adresse. Für das TCP-Ziel werden IPv4-Adresse, Port und Unit-ID eingestellt. Die Antwort erhält wieder die lokale RTU-Adresse. Der TCP-Verbindungsaufbau zählt zum Timeout.
- **Enable gateway forwarding** schaltet die Weiterleitung beim Speichern ein oder aus. Manuelle Tests bleiben möglich. Der offene Einrichtungs-Access-Point dient der Weboberfläche. Modbus TCP hat keine eigene Anmeldung. Nur in einem vertrauenswürdigen Netz betreiben, das Webpasswort ändern und den Einrichtungs-Access-Point nach Bedarf schützen oder abschalten.
- Die RTU-Adressen 1–247 sind für den Normalbetrieb vorgesehen. 248–254 sind für kompatible Sondergeräte zugelassen. Broadcasts an 0 werden gesperrt. Die Unit-ID, die Funktion und die Nutzdaten werden ohne gerätespezifische Registertabelle übertragen. Bei aktivierten Gateway-Ausnahmen meldet `0x0B` eine fehlende gültige Antwort, `0x0A` einen nicht verfügbaren Pfad. Das Gateway wiederholt Schreibbefehle nie automatisch. Ein Timeout lässt offen, ob das Gerät den Wert bereits übernommen hat.
- UART2 nutzt GPIO17 für TX und GPIO16 für RX mit automatischer Richtungsumschaltung des Canopus. Bei automatischen Stoppbits sendet das Gateway zwei und empfängt eines. Alternativ sind ein oder zwei feste Stoppbits möglich. Die Antwortzeit in ms zählt vom Sendestart bis zur letzten Antwort. Die Pause vor dem nächsten Auftrag beträgt bei Einstellung 0 genau 3,5 Zeichenzeiten, bei 1 mindestens 2 ms, bei 2–254 zusätzlich die angegebene Anzahl Millisekunden. Für lange Telegramme bei niedriger Baudrate die Antwortzeit erhöhen.

### Test und Diagnose

**Test request** verwendet die aktive Konfiguration und nullbasierte Adressen. Die Funktionen 01–04 lesen Bits oder Register. 05, 06, 15 und 16 schreiben nach Bestätigung einzelne oder mehrere Werte. Mehrere Werte als kommagetrennte Dezimalzahlen eingeben. In der Gegenrichtung geht der Test direkt an das eingestellte TCP-Ziel.

Beispiel für einen SDM630 mit Adresse 1 und 9600 Baud, 8N1. In **Gateway settings** 9600, None, 1 und z. B. 500 ms speichern. In **Test request** Unit ID 1, Funktion 04, Startadresse 0 und Anzahl 2 wählen. **Send request** liest die Spannung L1 gegen N. **Float32 · ABCD** zeigt beide Register als Messwert an. An Startadresse 70 liegt die Frequenz. Die Modbus-Register sind im Herstellerprotokoll beschrieben. [https://eastroneurope.com/images/uploads/products/protocol/SDM630_MODBUS_Protocol.pdf](https://eastroneurope.com/images/uploads/products/protocol/SDM630_MODBUS_Protocol.pdf)

Am Prüfstand antwortete der SDM630 bei **Canopus A ↔ SDM630 B** und **Canopus B ↔ SDM630 A** mit Schalterstellung **ON**. Bei gleicher Beschriftung auf beiden Seiten blieb der Empfang aus. Das Ergebnis gilt für das getestete Board. Eine Funktion des Schalters als Abschlusswiderstand ist nicht belegt.

**Scan bus** fragt im gewählten Bereich je Adresse einmal mit FC04 zwei Eingangsregister ab Adresse 0 ab. Auch eine gültige Modbus-Ausnahme bestätigt die Anwesenheit. Die Suche läuft ausschließlich auf Anforderung und lässt sich stoppen. Sie kann die Wartezeit anderer Aufträge erhöhen. **Responding** und **Not responding** zeigen das letzte Ergebnis je Adresse. Bei fehlendem RX sind Adresse, Schnittstellenparameter, Versorgung und RS485-Verbindung zu prüfen. Ein niedriger Ruhepegel ist nur ein Hinweis auf mögliche Polaritätsprobleme.

**Traffic monitor** zeigt die letzten bis zu 16 Aufträge mit Quelle, Dauer, Anfrage und Antwort. **Hex** zeigt Unit-ID und PDU sowie im TCP→RTU-Betrieb die RTU-Prüfsummen für Busanfragen und gültige Busantworten. **Pause** hält die Anzeige an. **Clear** löscht die flüchtigen Monitorwerte einschließlich Zählern. Nach einem Neustart beginnt die Aufzeichnung neu.

## LAN-Geräte über das Haus-WLAN verbinden

1. Unter **Network → WiFi Connection** das Haus-WLAN auswählen, die Zugangsdaten eintragen und **Save** drücken. Das Gateway erhält eine eigene Adresse per DHCP. Für eine feste Adresse hier **Static IP** einschalten.
2. Sobald **Connected** und eine IPv4-Adresse angezeigt werden, die Weboberfläche über diese Adresse oder das eigene Gateway-WLAN öffnen. Das LAN-Kabel zum Hausnetz abziehen.
3. Unter **WiFi to Ethernet Bridge** den Schalter **Enable Bridge** einschalten und speichern. Nach dem Neustart den Miniserver oder einen separaten Switch mit den gewünschten Endgeräten an RJ45 anschließen. Dieser Switch darf keine zweite Verbindung zum Hausnetz haben.
4. **Active** zeigt die laufende Weiterleitung an. Der Hausrouter vergibt die DHCP-Adressen der angeschlossenen Geräte. Die Anzeige **Learned IPv4 clients** zählt gelernte Adressen. Zum Prüfen die einzelnen Geräte vom Hausnetz aus aufrufen und den Miniserver in Loxone Config suchen.

Im Bridge-Modus behält das Gateway seine eigene WLAN-IP. Der Ethernet-Port arbeitet ohne eigene IP und ohne DHCP-Server. Die IPv4-Pseudo-Bridge merkt sich bis zu 16 Zuordnungen von IP- zu MAC-Adressen und leitet ARP, DHCP, IPv4-Broadcasts und Multicast weiter. Die automatische Gerätesuche hängt auch von den Broadcast- und Multicast-Einstellungen des Haus-WLANs ab. IPv6 und VLAN-Tags unterstützt die Bridge derzeit nicht.

Unter **Network → WiFi to Ethernet Bridge** stehen für jedes gelernte Gerät die IP-Adresse, die Ethernet-MAC am Kabel, der letzte beobachtete Verkehr und, wenn verfügbar, der Name aus DHCP oder einer lokalen DNS-Rückwärtsabfrage. Ein Klick auf die Adresse öffnet die HTTP-Startseite des Geräts in einem neuen Tab. Die Tabelle aktualisiert sich alle sechs Sekunden. **Last Seen** zeigt die letzte Aktivität an. Auch ein Gerät, das gerade keine Daten sendet, kann erreichbar sein.

Im Hausnetz können mehrere Geräte unter der WLAN-MAC des Gateways erscheinen. Die Bridge ordnet Antworten über die jeweilige IPv4-Adresse dem richtigen Ethernet-Gerät zu. Ein erstmals angeschlossenes Gerät mit gültiger DHCP-Lease kann bis zum ersten Datenverkehr fehlen. Ein Aufruf seiner bekannten IP-Adresse genügt oft. Für den nächsten Neustart oder Linkwechsel speichert das Gateway zuletzt gelernte IP-Adressen zusammen mit Subnetz, Netzmaske und Routeradresse im Flash. Bei passendem Netz fragt es diese Adressen gezielt am RJ45-Port per ARP ab. Nur bestätigte Geräte erscheinen wieder in der Tabelle.

Bei **Blocked** die Verbindung zum Haus-LAN entfernen und das Kabel am Gateway kurz abziehen. Beim nächsten Link prüft das Gateway den Anschluss erneut. Wird die Bridge oder **Enable WiFi** abgeschaltet, gelten nach dem Neustart wieder die gespeicherten Ethernet-Einstellungen.

## Updates über das Netzwerk

1. Unter **System** die Datei für Firmware oder Web-UI auswählen. Die Dateinamen beginnen mit `MAIN_InnoTCPGateway_Fw_` oder `UI_InnoTCPGateway_Fw_`.
2. **Update** bestätigen. Die Anzeige verfolgt die Übertragung und prüft nach dem Neustart die erwartete Version.
3. Wenn sich die Weboberfläche wegen eines fehlenden oder beschädigten SPIFFS-Abbilds nicht öffnen lässt, am Gateway den Pfad `/recovery` öffnen und das Web-UI-Abbild nach der Anmeldung erneut einspielen.

Für den Wechsel von der alten Statusseite beide Abbilder einspielen. Ab Web-UI `V.2026.12.13-005` liest **System → Latest** die Dateien `VersionMain.txt` und `VersionUi.txt` von `main` und prüft, ob die jeweilige BIN-Datei online ist. **No build** bedeutet, dass die zur Versionsnummer passende Datei fehlt. **Unavailable** bedeutet, dass der Browser die Online-Version nicht ermitteln konnte. Lokale Updates sind weiterhin möglich.

Beide **Download**-Links öffnen den Ordner [https://github.com/sevelm/InnoTCP-Gateway/tree/main/build](https://github.com/sevelm/InnoTCP-Gateway/tree/main/build). Dort die passende BIN-Datei mit der unter **Latest** angezeigten Version auswählen und über **Download raw file** herunterladen.

### Neue Version auf GitHub bereitstellen

1. Für jede geänderte Komponente die Versionsnummer in `VersionMain.txt` oder `VersionUi.txt` erhöhen. Bereits veröffentlichte Dateinamen beibehalten und für neue Builds eine neue Nummer verwenden.
2. Den zugehörigen PlatformIO-Build ausführen. Für die öffentliche Hauptfirmware ohne lokale WLAN-Konfiguration bauen. Die versionierten BIN-Dateien aus `build/` prüfen.
3. Die geänderten Versionsdateien, Quelltexte und zugehörigen BIN-Dateien zusammen committen und auf `main` pushen. Die Systemseite erkennt die Dateien anschließend ohne separates GitHub-Release.

Die Weboberfläche verwendet HTTP im lokalen Netz. Geräteeinstellungen und Anmeldedaten liegen auf dem Board. Lokale Hardwareunterlagen, Zugangsdaten und Build-Zwischendateien bleiben im Arbeitsordner.
