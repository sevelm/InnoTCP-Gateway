"use strict";

(() => {
    const ethForm = document.getElementById("eth-form");
    const wifiForm = document.getElementById("wifi-form");
    const apForm = document.getElementById("ap-form");
    const scanButton = document.getElementById("scan-button");
    const scanStatus = document.getElementById("scan-status");
    const scanResults = document.getElementById("scan-results");
    const scanTable = document.getElementById("scan-table");
    const datalist = document.getElementById("wifi-networks");
    let restarting = false;

    function setText(id, value) {
        document.getElementById(id).textContent = value ?? "–";
    }

    function showIp(address) {
        return !address || address === "0.0.0.0" ? "–" : address;
    }

    function updateStatus(status) {
        const { lan, wlan, ap } = status;
        let ethStatus = "Kein Link";
        if (!lan.started) {
            ethStatus = "Initialisierung fehlgeschlagen";
        } else if (lan.linked) {
            ethStatus = lan.currentAddress === "0.0.0.0" ? "Warte auf IP" : "Verbunden";
        }
        setText("eth-status", ethStatus);
        setText("eth-current", lan.linked ? showIp(lan.currentAddress) : "–");
        setText("wifi-status", wlan.connected ? "Verbunden" : wlan.enabled ? "Getrennt" : "Deaktiviert");
        setText("wifi-connected-ssid", wlan.connectedSsid);
        setText("wifi-current", wlan.connected ? showIp(wlan.currentAddress) : "–");
        setText("wifi-signal", wlan.signal === undefined ? "–" : wlan.signal + " %");
        setText("wifi-rssi", wlan.rssi === undefined ? "–" : wlan.rssi + " dBm");
        setText("ap-current", ap.enabled ? showIp(ap.address) : "–");
    }

    function syncFields() {
        document.getElementById("wifi-fields").disabled = !wifiForm.elements.namedItem("enabled").checked;
        for (const form of [ethForm, wifiForm]) {
            const useStatic = form.elements.namedItem("static").checked;
            for (const input of form.querySelectorAll("[data-static-ip]")) {
                input.disabled = !useStatic;
                input.required = useStatic && ["address", "netmask"].includes(input.name);
            }
        }
    }

    function populate(status) {
        for (const [form, info] of [[ethForm, status.lan], [wifiForm, status.wlan]]) {
            for (const name of ["address", "netmask", "gateway", "dns1", "dns2", "mac"]) {
                form.elements.namedItem(name).value = info[name] === "0.0.0.0" ? "" : info[name] || "";
            }
            form.elements.namedItem("static").checked = info.static;
        }

        wifiForm.elements.namedItem("ssid").value = status.wlan.ssid;
        wifiForm.elements.namedItem("enabled").checked = status.wlan.enabled;
        wifiForm.elements.namedItem("password").placeholder = status.wlan.hasPassword
            ? "Gespeichertes Passwort beibehalten" : "";
        document.getElementById("wifi-clear-label").hidden = !status.wlan.hasPassword;

        apForm.elements.namedItem("ssid").value = status.ap.ssid;
        apForm.elements.namedItem("enabled").checked = status.ap.enabled;
        apForm.elements.namedItem("password").placeholder = status.ap.hasPassword
            ? "Gespeichertes Passwort beibehalten" : "";
        syncFields();
    }

    async function save(form, event) {
        event.preventDefault();
        if (!window.confirm("Die Netzwerkeinstellungen werden gespeichert und das Gateway startet neu. Fortfahren?")) {
            return;
        }
        const button = form.querySelector("button[type=submit]");
        const status = form.querySelector(".message");
        button.disabled = true;
        try {
            const result = await Gateway.post(form.dataset.endpoint, Gateway.formValues(form));
            restarting = true;
            await Gateway.waitForRestart(result, status);
        } catch (error) {
            Gateway.message(status, error.message, "error");
        } finally {
            if (!restarting) button.disabled = false;
        }
    }

    function showNetworks(networks) {
        scanResults.replaceChildren();
        datalist.replaceChildren();

        for (const network of networks.sort((a, b) => b.rssi - a.rssi)) {
            const option = document.createElement("option");
            option.value = network.ssid;
            datalist.append(option);

            const row = scanResults.insertRow();
            const select = document.createElement("button");
            select.type = "button";
            select.className = "link-button";
            select.textContent = network.ssid;
            select.addEventListener("click", () => {
                wifiForm.elements.namedItem("enabled").checked = true;
                wifiForm.elements.namedItem("ssid").value = network.ssid;
                wifiForm.elements.namedItem("password").value = "";
                wifiForm.elements.namedItem("clearPassword").checked = !network.secure;
                syncFields();
                wifiForm.elements.namedItem(network.secure ? "password" : "ssid").focus();
            });
            row.insertCell().append(select);
            row.insertCell().textContent = network.rssi + " dBm";
            row.insertCell().textContent = network.secure ? "Geschützt" : "Offen";
        }
        scanTable.hidden = networks.length === 0;
        Gateway.message(scanStatus, networks.length === 0 ? "Keine WLAN-Netze gefunden." : "");
    }

    scanButton.addEventListener("click", async () => {
        scanButton.disabled = true;
        scanTable.hidden = true;
        Gateway.message(scanStatus, "WLAN-Netze werden gesucht …");
        try {
            await Gateway.post("/api/network/scan");
            for (let attempt = 0; attempt < 20; attempt += 1) {
                await Gateway.delay(700);
                const result = await Gateway.api("/api/network/scan");
                if (!result.running) {
                    showNetworks(result.networks);
                    return;
                }
            }
            Gateway.message(scanStatus, "Die Suche hat zu lange gedauert.", "error");
        } catch (error) {
            Gateway.message(scanStatus, error.message, "error");
        } finally {
            scanButton.disabled = false;
        }
    });

    ethForm.addEventListener("change", syncFields);
    wifiForm.addEventListener("change", syncFields);
    for (const form of [ethForm, wifiForm, apForm]) {
        form.addEventListener("submit", event => save(form, event));
    }

    Gateway.api("/api/network").then(status => {
        updateStatus(status);
        populate(status);
        for (const form of [ethForm, wifiForm, apForm]) {
            form.querySelector("button[type=submit]").disabled = false;
        }
        setInterval(async () => {
            if (!restarting) {
                try { updateStatus(await Gateway.api("/api/network")); } catch {}
            }
        }, 6000);
    }).catch(error => Gateway.message(ethForm.querySelector(".message"), error.message, "error"));
})();
