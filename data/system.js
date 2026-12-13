"use strict";

(() => {
    const githubRaw = "https://raw.githubusercontent.com/sevelm/InnoTCP-Gateway/main";
    const versionFormat = /^V\.\d{4}\.\d{2}\.\d{2}-\d{3}$/;
    const types = {
        ui: { route: "/uploadui", versionField: "uiVersion", file: "VersionUi.txt", prefix: "UI_InnoTCPGateway_Fw_" },
        main: { route: "/uploadfw", versionField: "firmwareVersion", file: "VersionMain.txt", prefix: "MAIN_InnoTCPGateway_Fw_" },
    };
    const deviceName = document.getElementById("device-name");
    const localDateTime = document.getElementById("device-date-time");
    let changing = false;

    function showText(id, value) {
        document.getElementById(id).textContent = value || "–";
    }

    async function loadLatest(kind) {
        const { file, prefix } = types[kind];
        const id = kind + "-latest";
        const controller = new AbortController();
        const timer = setTimeout(() => controller.abort(), 8000);
        const options = { cache: "no-store", signal: controller.signal, referrerPolicy: "no-referrer" };
        try {
            const response = await fetch(githubRaw + "/" + file, options);
            if (!response.ok) throw new Error("Cannot read version");
            const version = (await response.text()).trim();
            if (!versionFormat.test(version)) throw new Error("Invalid version");

            // A version file alone does not mean that its image was pushed.
            const url = githubRaw + "/build/" + prefix + version + ".bin";
            const image = await fetch(url, { ...options, method: "HEAD" });
            if (image.status === 404) return showText(id, "No build");
            if (!image.ok) throw new Error("Cannot check image");
            showText(id, version);
        } catch {
            showText(id, "Unavailable");
        } finally {
            clearTimeout(timer);
        }
    }

    function sendImage(route, file, progress) {
        return new Promise((resolve, reject) => {
            const upload = new XMLHttpRequest();
            upload.open("POST", route);
            upload.timeout = 120000;
            upload.setRequestHeader("Content-Type", "application/octet-stream");
            upload.setRequestHeader("X-Update-Filename", file.name);
            upload.upload.onprogress = event => {
                if (event.lengthComputable) progress.value = 100 * event.loaded / event.total;
            };
            upload.ontimeout = () => reject(new Error("The upload timed out."));
            upload.onerror = () => reject(new Error("The connection was interrupted during the upload."));
            upload.onload = () => {
                if (upload.status === 401) {
                    location.assign("/login.html");
                    reject(new Error("Login required."));
                    return;
                }
                if (upload.status !== 200) {
                    reject(new Error(upload.responseText || "Update failed."));
                    return;
                }
                try {
                    resolve(JSON.parse(upload.responseText));
                } catch {
                    reject(new Error("The gateway did not confirm the upload."));
                }
            };
            upload.send(file);
        });
    }

    async function update(event) {
        event.preventDefault();
        const form = event.currentTarget;
        const kind = form.dataset.update;
        const input = form.querySelector("input[type=file]");
        const report = document.getElementById(kind + "-message");
        const progress = document.getElementById(kind + "-progress");
        const file = input.files[0];
        const prefix = types[kind].prefix;
        if (!file || file.size === 0 || !file.name.startsWith(prefix) ||
            !file.name.endsWith(".bin") || !versionFormat.test(file.name.slice(prefix.length, -4))) {
            Gateway.message(report, "Select a matching InnoTCP-Gateway image.", "error");
            return;
        }
        if (changing || !window.confirm("The update will be installed and the gateway will restart. Continue?")) {
            return;
        }

        changing = true;
        Gateway.setBusy(true);
        for (const button of document.querySelectorAll(".update-form button")) button.disabled = true;
        progress.hidden = false;
        progress.value = 0;
        Gateway.message(report, "Uploading image...");
        try {
            const result = await sendImage(types[kind].route, file, progress);
            progress.value = 100;
            input.value = "";
            form.querySelector(".file-name").textContent = "No file chosen";
            await Gateway.waitForRestart(result, report, types[kind].versionField);
        } catch (error) {
            Gateway.message(report, error.message, "error");
        } finally {
            Gateway.setBusy(false);
            changing = false;
            for (const button of document.querySelectorAll(".update-form button")) button.disabled = false;
        }
    }

    function showDevice(status, initial) {
        if (initial) {
            deviceName.value = status.name;
            localDateTime.value = status.localTime;
            document.querySelector("#device-name-form button").disabled = false;
        }
        showText("device-current-time", status.localTime?.replace("T", " "));
        showText("device-board", status.board);
        showText("device-chip", status.chip + " · Rev. " + status.chipRevision);
        showText("device-flash", (status.flashSize / 1048576).toFixed(0) + " MB");
    }

    async function refreshDevice(initial = false) {
        const status = await Gateway.api("/api/device");
        showDevice(status, initial);
        return status;
    }

    async function saveDeviceForm(form, values, button) {
        const status = form.querySelector(".message");
        button.disabled = true;
        try {
            const result = await Gateway.post(form.dataset.endpoint, values);
            Gateway.message(status, result, "ok");
            if (form.id === "device-password-form") {
                form.reset();
                location.assign("/login.html");
            } else if (form.id === "device-time-form") {
                const device = await refreshDevice();
                localDateTime.value = device.localTime;
            }
        } catch (error) {
            Gateway.message(status, error.message, "error");
        } finally {
            button.disabled = false;
        }
    }

    for (const form of document.querySelectorAll(".update-form")) {
        const input = form.querySelector("input[type=file]");
        const filename = form.querySelector(".file-name");
        input.addEventListener("change", () => {
            filename.textContent = input.files[0]?.name || "No file chosen";
        });
        form.addEventListener("submit", update);
    }
    for (const form of document.querySelectorAll("#device form[data-endpoint]")) {
        form.addEventListener("submit", event => {
            event.preventDefault();
            if (form.id === "device-password-form" &&
                form.elements.namedItem("password").value !== form.elements.namedItem("confirm").value) {
                Gateway.message(form.querySelector(".message"), "The passwords do not match.", "error");
                return;
            }
            saveDeviceForm(form, Gateway.formValues(form), form.querySelector("button[type=submit]"));
        });
    }

    document.getElementById("use-pc-time").addEventListener("click", event => {
        const form = document.getElementById("device-time-form");
        const epoch = String(Math.floor(Date.now() / 1000));
        saveDeviceForm(form, new URLSearchParams({ epoch }), event.currentTarget);
    });

    document.getElementById("reboot-device").addEventListener("click", async event => {
        if (!window.confirm("Reboot the gateway now?")) return;
        const button = event.currentTarget;
        const status = document.getElementById("reboot-status");
        button.disabled = true;
        try {
            const result = await Gateway.post("/api/device/reboot");
            await Gateway.waitForRestart(result, status);
        } catch (error) {
            Gateway.message(status, error.message, "error");
        } finally {
            button.disabled = false;
        }
    });

    Gateway.api("/api/status").then(status => {
        showText("ui-current", status.uiVersion);
        showText("main-current", status.firmwareVersion);
    }).catch(error => Gateway.message(document.getElementById("ui-message"), error.message, "error"));
    refreshDevice(true).catch(error => Gateway.message(document.getElementById("reboot-status"), error.message, "error"));
    setInterval(() => {
        if (!changing) refreshDevice().catch(() => {});
    }, 5000);
    loadLatest("ui");
    loadLatest("main");
})();
