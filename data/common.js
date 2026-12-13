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
            throw new Error("Login required.");
        }
        if (!response.ok) {
            throw new Error((await response.text()) || "Request failed.");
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
            : location.pathname === "/system.html" ? "system" : "home";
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
            if (!response.ok) throw new Error("Navigation is unavailable.");
            bar.innerHTML = await response.text();
            setNav();
            await checkConnection();
            setInterval(checkConnection, 6000);
        } catch (error) {
            bar.textContent = error.message;
        }
    }

    async function checkConnection() {
        if (busy) return;

        const connection = document.getElementById("connection-status");
        const controller = new AbortController();
        const timer = setTimeout(() => controller.abort(), 3500);
        try {
            await api("/api/status", { signal: controller.signal });
            connection.hidden = true;
        } catch {
            if (!busy) connection.hidden = false;
        } finally {
            clearTimeout(timer);
        }
    }

    async function waitForRestart(result, element, versionField) {
        setBusy(true);
        message(element, result.message || "The gateway is restarting.", "ok");
        if (result.nextAddress && result.nextAddress !== location.hostname) {
            const address = document.createElement("a");
            address.href = "http://" + result.nextAddress + "/";
            address.textContent = address.href;
            element.append(" New address after restart ", address);
            return true;
        }

        for (let attempt = 0; attempt < 22; attempt += 1) {
            await delay(2000);
            const controller = new AbortController();
            const timer = setTimeout(() => controller.abort(), 1800);
            try {
                const state = await api("/api/health", { signal: controller.signal });
                if (state.bootId === result.bootId) continue;
                if (versionField && state[versionField] !== result.version) {
                    message(element, "The gateway restarted. The expected version was not detected.", "error");
                    setBusy(false);
                    return false;
                }
                message(element, "The gateway is online again.", "ok");
                location.assign(state.uiReady ? "/" : "/recovery");
                return true;
            } catch {
                // A restart interrupts the HTTP connection for a short time.
            } finally {
                clearTimeout(timer);
            }
        }
        message(element, "Restart not confirmed. Check the current IP in the serial monitor.", "error");
        setBusy(false);
        return false;
    }

    loadNavbar();
    return { api, post, formValues, message, delay, waitForRestart, setBusy };
})();
