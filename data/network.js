"use strict";

(() => {
    const ethForm = document.getElementById("eth-form");
    const wifiForm = document.getElementById("wifi-form");
    const bridgeForm = document.getElementById("bridge-form");
    const bridgeEnabled = document.getElementById("bridge_enable");
    const bridgeSave = document.getElementById("bridge-save");
    const bridgeDevices = document.getElementById("bridge-devices");
    const apForm = document.getElementById("ap-form");
    const ethStatic = document.getElementById("eth_dhcp-toggle");
    const wifiStatic = document.getElementById("wifi_dhcp-toggle");
    const wifiEnabled = document.getElementById("wifi_enable");
    const apEnabled = document.getElementById("wifi_ap_enable");
    const apProtected = document.getElementById("wifi_ap_protected");
    const wifiSsid = document.getElementById("wifi_ssid");
    const wifiPassword = document.getElementById("wifi_password");
    const apPassword = document.getElementById("wifi_ap_password");
    const clearWifiPassword = document.getElementById("wifi_clear_password");
    const scanPanel = document.getElementById("wifi-options-results");
    const scanButton = document.getElementById("wifi_rescan_btn");
    const scanMessage = document.getElementById("wifi_scan_message");
    const scanResults = document.getElementById("wifi_scan_results");
    const wifiNetworks = document.getElementById("wifi_ssid_list");
    const confirmation = document.getElementById("confirmation-popup");
    let saving = false;
    let bridgeConfigured = false;
    let wifiAddress = "";
    let apHasPassword = false;

    function displayAddress(value) {
        return value && value !== "0.0.0.0" ? value : "";
    }

    function setIpFields(form, settings) {
        for (const input of form.querySelectorAll("[data-ip-field]")) {
            input.value = displayAddress(settings[input.name]);
        }
    }

    function toggleIpFields(form, enabled) {
        for (const input of form.querySelectorAll("[data-ip-field]")) {
            input.disabled = !enabled;
            input.required = enabled && (input.name === "address" || input.name === "netmask");
        }
    }

    function setEthernetInfo(settings) {
        setIpFields(ethForm, settings);
        document.getElementById("eth_mac-address").value = settings.mac || "";
        ethStatic.checked = settings.static;
        toggleIpFields(ethForm, ethStatic.checked);
    }

    function signalQuality(rssi) {
        if (rssi >= -50) return "Excellent";
        if (rssi >= -60) return "Good";
        if (rssi >= -70) return "Fair";
        return "Weak";
    }

    function setWifiStatus(settings) {
        wifiAddress = settings.connected ? displayAddress(settings.currentAddress) : "";
        document.getElementById("wifi_current_address").textContent = wifiAddress || "–";
        document.getElementById("wifi_connected").textContent = settings.connected
            ? "Connected" : settings.enabled ? "Disconnected" : "Disabled";
        document.getElementById("wifi_ssid_selected").textContent = settings.connectedSsid || "–";
        document.getElementById("wifi_signal").textContent = settings.rssi === undefined
            ? "–" : signalQuality(settings.rssi);
        document.getElementById("wifi_rssi").textContent = settings.rssi === undefined
            ? "–" : settings.rssi + " dBm";
    }

    function updateBridgeButton() {
        bridgeSave.disabled = bridgeEnabled.disabled || bridgeEnabled.checked === bridgeConfigured;
    }

    function lastSeen(seconds) {
        if (!Number.isFinite(seconds)) return "–";
        if (seconds < 10) return "Just now";
        if (seconds < 60) return seconds + " s ago";
        if (seconds < 3600) return Math.floor(seconds / 60) + " min ago";
        if (seconds < 86400) return Math.floor(seconds / 3600) + " h ago";
        return Math.floor(seconds / 86400) + " d ago";
    }

    function showBridgeDevices(bridge) {
        const devices = bridge.active && Array.isArray(bridge.devices) ? bridge.devices : [];
        bridgeDevices.hidden = !devices.length;
        document.getElementById("bridge-waiting").hidden = !bridge.active || bridge.clients !== 0;
        const body = bridgeDevices.tBodies[0];
        while (body.rows.length > devices.length) body.deleteRow(-1);
        devices.forEach((device, index) => {
            let row = body.rows[index];
            if (!row) {
                row = body.insertRow();
                for (const header of bridgeDevices.tHead.rows[0].cells) {
                    row.insertCell().dataset.label = header.textContent;
                }
                const link = document.createElement("a");
                link.target = "_blank";
                link.rel = "noopener noreferrer";
                row.cells[1].append(link);
            }
            row.cells[0].textContent = device.name || "–";
            const link = row.cells[1].firstElementChild;
            link.textContent = device.ip;
            link.href = "http://" + device.ip + "/";
            row.cells[2].textContent = device.mac;
            row.cells[3].textContent = lastSeen(device.lastSeenSeconds);
        });
    }

    function setBridgeStatus(bridge, wlan) {
        // The UI can be installed before the matching main firmware.
        if (!bridge) return;
        if (bridge.enabled !== bridgeConfigured) {
            bridgeConfigured = bridge.enabled;
            bridgeEnabled.checked = bridgeConfigured;
        }
        document.getElementById("bridge-section").hidden = !wlan.enabled && !bridgeConfigured;
        bridgeEnabled.disabled = !bridgeConfigured && !wifiAddress;
        updateBridgeButton();
        ethForm.hidden = bridgeConfigured;
        document.getElementById("ethernet-settings-title").hidden = bridgeConfigured;
        document.getElementById("ethernet-bridge-info").hidden = !bridgeConfigured;
        document.getElementById("ethernet-bridge-status").textContent = bridge.status;
        const address = document.getElementById("bridge-address");
        address.textContent = wifiAddress || "(waiting for WiFi)";
        if (wifiAddress) address.href = "http://" + wifiAddress + "/";
        else address.removeAttribute("href");
        document.getElementById("bridge-clients-row").hidden = !bridge.active;
        document.getElementById("bridge-clients").textContent = bridge.clients;
        showBridgeDevices(bridge);
        document.getElementById("bridge-help").textContent = bridgeEnabled.disabled
            ? "Connect to WiFi to enable the bridge."
            : "Connect RJ45 to a device or a separate switch. DHCP clients get their address from the home router.";
    }

    function toggleWifiInputFields() {
        const enabled = wifiEnabled.checked;
        document.getElementById("wifi_input_fields").hidden = !enabled;
        wifiSsid.disabled = wifiPassword.disabled = wifiStatic.disabled = !enabled;
        wifiSsid.required = enabled;
        toggleIpFields(wifiForm, enabled && wifiStatic.checked);
        scanPanel.hidden = !enabled;
    }

    function toggleWifiApInputFields() {
        document.getElementById("wifi_ap_protection_row").hidden = !apEnabled.checked;
        apProtected.disabled = !apEnabled.checked;
        const passwordEnabled = apEnabled.checked && apProtected.checked;
        document.getElementById("wifi_ap_password_row").hidden = !passwordEnabled;
        apPassword.disabled = !passwordEnabled;
        apPassword.required = passwordEnabled && !apHasPassword;
    }

    function confirmRestart(form) {
        let text = "The system will restart. Do you want to proceed?";
        if (form === bridgeForm && bridgeEnabled.checked) {
            text = "After restart, disconnect RJ45 from the home LAN and connect the wired devices. " +
                "The gateway will use its WiFi address " + wifiAddress + ". Enable the bridge?";
        } else if (form === wifiForm && bridgeConfigured && !wifiEnabled.checked) {
            text = "Turning off WiFi also turns off the bridge and restores the Ethernet settings. Restart now?";
        }
        document.getElementById("confirmation-popup-text").textContent = text;
        return new Promise(resolve => {
            confirmation.returnValue = "";
            confirmation.addEventListener("close", () => {
                resolve(confirmation.returnValue === "yes");
            }, { once: true });
            confirmation.showModal();
        });
    }

    async function save(form, event) {
        event.preventDefault();
        if (saving) return;
        saving = true;
        const button = form.querySelector("button[type=submit]");
        const status = form.querySelector(".message");
        let restarting = false;
        try {
            if (!(await confirmRestart(form))) return;
            const values = Gateway.formValues(form);
            if (form === bridgeForm) values.set("enabled", bridgeEnabled.checked ? "1" : "0");
            if (form === apForm && apEnabled.checked && !apProtected.checked) values.set("open", "1");
            button.disabled = true;
            const result = await Gateway.post(form.dataset.endpoint, values);
            restarting = await Gateway.waitForRestart(result, status);
        } catch (error) {
            Gateway.message(status, error.message, "error");
        } finally {
            if (!restarting) {
                saving = false;
                button.disabled = false;
                updateBridgeButton();
            }
        }
    }

    function showNetworks(networks) {
        scanResults.replaceChildren();
        wifiNetworks.replaceChildren();
        if (networks.length === 0) {
            Gateway.message(scanMessage, "No WiFi networks found.");
            return;
        }

        const table = document.createElement("table");
        const header = table.createTHead().insertRow();
        for (const title of ["Name", "Signal", "Encryption"]) {
            const cell = document.createElement("th");
            cell.scope = "col";
            cell.textContent = title;
            header.append(cell);
        }

        const body = table.createTBody();
        for (const network of [...networks].sort((a, b) => b.rssi - a.rssi)) {
            const option = document.createElement("option");
            option.value = network.ssid;
            wifiNetworks.append(option);

            const row = body.insertRow();
            const select = document.createElement("button");
            select.type = "button";
            select.className = "link-button";
            select.textContent = network.ssid;
            select.addEventListener("click", () => {
                wifiSsid.value = network.ssid;
                wifiPassword.value = "";
                clearWifiPassword.value = network.secure ? "0" : "1";
                wifiSsid.focus();
            });

            row.insertCell().append(select);
            row.insertCell().textContent = signalQuality(network.rssi);
            row.insertCell().textContent = network.secure ? "Secured" : "Open";
        }
        scanResults.append(table);
        Gateway.message(scanMessage, "");
    }

    async function startWifiScan() {
        scanButton.disabled = true;
        scanResults.replaceChildren();
        Gateway.message(scanMessage, "Scanning...");
        try {
            await Gateway.post("/api/network/scan");
            for (let attempt = 0; attempt < 20; attempt++) {
                await Gateway.delay(700);
                const result = await Gateway.api("/api/network/scan");
                if (!Array.isArray(result?.networks) || typeof result.running !== "boolean") {
                    throw new Error("The scan endpoint did not return WiFi networks.");
                }
                if (!result.running) {
                    showNetworks(result.networks);
                    return;
                }
            }
            Gateway.message(scanMessage, "The WiFi scan timed out.", "error");
        } catch (error) {
            Gateway.message(scanMessage, error.message, "error");
        } finally {
            scanButton.disabled = false;
        }
    }

    ethStatic.addEventListener("change", () => toggleIpFields(ethForm, ethStatic.checked));
    wifiStatic.addEventListener("change", toggleWifiInputFields);
    wifiEnabled.addEventListener("change", toggleWifiInputFields);
    apEnabled.addEventListener("change", toggleWifiApInputFields);
    apProtected.addEventListener("change", toggleWifiApInputFields);
    bridgeEnabled.addEventListener("change", updateBridgeButton);
    wifiSsid.addEventListener("input", () => { clearWifiPassword.value = "0"; });
    scanButton.addEventListener("click", startWifiScan);

    for (const form of [ethForm, wifiForm, bridgeForm, apForm]) {
        form.addEventListener("submit", event => save(form, event));
    }

    Gateway.api("/api/network").then(({ lan, wlan, ap, bridge }) => {
        setEthernetInfo(lan);
        document.getElementById("eth_btn_save").disabled = false;

        wifiEnabled.checked = wlan.enabled;
        wifiStatic.checked = wlan.static;
        wifiSsid.value = wlan.ssid;
        wifiPassword.placeholder = wlan.hasPassword ? "Unchanged" : "";
        document.getElementById("wifi_mac-address").value = wlan.mac || "";
        setIpFields(wifiForm, wlan);
        setWifiStatus(wlan);
        setBridgeStatus(bridge, wlan);
        toggleWifiInputFields();
        document.getElementById("wifi_btn_save").disabled = false;

        apEnabled.checked = ap.enabled;
        apHasPassword = ap.hasPassword;
        apProtected.checked = apHasPassword;
        document.getElementById("wifi_ap_address_row").hidden = !ap.enabled;
        document.getElementById("wifi_ap_address").textContent = displayAddress(ap.address) || "–";
        document.getElementById("wifi_ap_ssid").value = ap.ssid;
        apPassword.placeholder = ap.hasPassword ? "Unchanged" : "8 to 63 characters";
        toggleWifiApInputFields();
        document.getElementById("wifi_ap_btn_save").disabled = false;

        setInterval(async () => {
            if (!saving) {
                try {
                    const network = await Gateway.api("/api/network");
                    if (saving) return;
                    setWifiStatus(network.wlan);
                    setBridgeStatus(network.bridge, network.wlan);
                } catch {}
            }
        }, 6000);
    }).catch(error => Gateway.message(ethForm.querySelector(".message"), error.message, "error"));
})();
