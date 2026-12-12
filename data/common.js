"use strict";

window.Gateway = (() => {
    let busy = false;

    function delay(ms) {
        return new Promise(resolve => setTimeout(resolve, ms));
    }

    async function api(path, options = {}) {
        const response = await fetch(path, { cache: "no-store", ...options });
        if (response.status === 401) {
            location.assign("/login.html");
            throw new Error("Anmeldung erforderlich.");
        }
        if (!response.ok) {
            throw new Error((await response.text()) || "Anfrage fehlgeschlagen.");
        }
        return response.headers.get("content-type")?.includes("application/json")
            ? response.json() : response.text();
    }

    function post(path, values = new URLSearchParams()) {
        return api(path, { method: "POST", body: values });
    }

    function formValues(form) {
        return new URLSearchParams(new FormData(form));
    }

    function message(element, value, tone = "") {
        element.textContent = value;
        element.dataset.tone = tone;
    }

    function setBusy(value) {
        busy = value;
    }

    function setNav() {
        const active = location.pathname === "/network.html"
            ? "network"
            : location.pathname === "/system.html"
                ? (location.hash === "#device" ? "device" : "system") : "home";
        document.querySelectorAll("[data-nav]").forEach(link => {
            if (link.dataset.nav === active) {
                link.setAttribute("aria-current", "page");
            } else {
                link.removeAttribute("aria-current");
            }
        });
    }

    async function loadNavbar() {
        const bar = document.getElementById("navbar");
        if (!bar) return;

        try {
            const response = await fetch("/navbar.html", { cache: "no-store" });
            if (response.redirected) {
                location.assign(response.url);
                return;
            }
            if (!response.ok) throw new Error("Navigation ist momentan nicht verfügbar.");
            bar.innerHTML = await response.text();
            setNav();
            window.addEventListener("hashchange", setNav);
            await checkConnection();
            setInterval(checkConnection, 6000);
        } catch (error) {
            bar.textContent = error.message;
        }
    }

    async function checkConnection() {
        if (busy) return;

        const connection = document.getElementById("connection-status");
        const device = document.getElementById("sidebar-device");
        const controller = new AbortController();
        const timer = setTimeout(() => controller.abort(), 3500);
        try {
            const status = await api("/api/status", { signal: controller.signal });
            connection.hidden = true;
            device.textContent = status.deviceName;
            device.hidden = !status.deviceName || status.deviceName === "InnoTCP-Gateway";
        } catch {
            if (!busy) connection.hidden = false;
        } finally {
            clearTimeout(timer);
        }
    }

    async function waitForRestart(result, element, versionField) {
        setBusy(true);
        message(element, result.message || "Das Gateway startet neu.", "ok");
        if (result.nextAddress && result.nextAddress !== location.hostname) {
            const address = document.createElement("a");
            address.href = "http://" + result.nextAddress + "/";
            address.textContent = address.href;
            element.append(" Neue Adresse nach dem Neustart ", address);
            return;
        }

        for (let attempt = 0; attempt < 22; attempt += 1) {
            await delay(2000);
            const controller = new AbortController();
            const timer = setTimeout(() => controller.abort(), 1800);
            try {
                const state = await api("/api/health", { signal: controller.signal });
                if (state.bootId === result.bootId) continue;
                if (versionField && state[versionField] !== result.version) {
                    message(element, "Das Gateway läuft wieder. Die erwartete Version wurde nicht erkannt.", "error");
                    setBusy(false);
                    return;
                }
                message(element, "Das Gateway läuft wieder.", "ok");
                location.assign(state.uiReady ? "/" : "/recovery");
                return;
            } catch {
                // A restart interrupts the HTTP connection for a short time.
            } finally {
                clearTimeout(timer);
            }
        }
        message(element, "Neustart noch nicht bestätigt. Die aktuelle IP steht im seriellen Monitor.", "error");
        setBusy(false);
    }

    loadNavbar();
    return { api, post, formValues, message, delay, waitForRestart, setBusy };
})();
