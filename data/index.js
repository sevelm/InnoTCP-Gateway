"use strict";

(() => {
    const $ = id => document.getElementById(id);
    const settings = $("settings");
    const fields = settings.elements;
    const manual = $("manual");
    const test = manual.elements;
    const scan = $("scan-form");
    const base = "/api/modbus";
    const defaults = {
        inverse: 0, enabled: 1, exceptions: 1, port: 502, localUnit: 1,
        targetIp: "", targetPort: 502, targetUnit: 1,
        baud: 19200, parity: "N", stop: 0, timeout: 200, delay: 1
    };
    let config, state, lastTest;
    let paused = false;
    let restarting = false;
    let sending = false;
    let polling = false;
    let log = [];
    let lastLog = -1;
    let waitingFor = null;
    const say = (id, value, tone = "") => Gateway.message($(id), value, tone);
    const post = (path, values) => Gateway.post(base + path, new URLSearchParams(values));

    function time(seconds) {
        const part = n => String(Math.floor(n)).padStart(2, "0");
        return part(seconds / 3600) + ":" + part(seconds / 60 % 60) + ":" + part(seconds % 60);
    }

    function ranges(numbers) {
        const result = [];
        for (let i = 0; i < numbers.length; i++) {
            const start = numbers[i];
            while (numbers[i + 1] === numbers[i] + 1) i++;
            result.push(start === numbers[i] ? start : start + "–" + numbers[i]);
        }
        return result.join(", ") || "–";
    }

    function showMapping() {
        const inverse = fields.inverse.value === "1";
        $("target").hidden = !inverse;
        fields.targetIp.required = inverse;
        $("port-field").hidden = inverse;
        $("mapping").textContent = inverse
            ? "Only the selected RTU unit is forwarded to the TCP device."
            : "The TCP unit ID selects the RTU device. Use a unique ID for each device. The setup access point is for web management only.";
    }

    function fill(s) {
        for (const key of Object.keys(defaults)) {
            const field = fields.namedItem(key);
            if (field.type === "checkbox") field.checked = Boolean(s[key]);
            else field.value = s[key];
        }
        say("settings-message", "");
        showMapping();
    }

    function toggleSettings(open) {
        if (open) fill(config);
        settings.hidden = !open;
        $("edit").setAttribute("aria-expanded", String(open));
        $("edit").disabled = open;
    }

    $("edit").onclick = () => toggleSettings(true);
    $("cancel").onclick = () => toggleSettings(false);
    $("defaults").onclick = () => {
        fill(defaults);
        say("settings-message", "Defaults loaded. Save to apply them.");
    };
    fields.inverse.onchange = showMapping;
    settings.onsubmit = async event => {
        event.preventDefault();
        if (restarting) return;
        const values = Gateway.formValues(settings);
        for (const key of ["enabled", "exceptions"]) values.set(key, fields[key].checked ? "1" : "0");
        if (fields.inverse.value === "0") {
            for (const key of ["localUnit", "targetIp", "targetUnit", "targetPort"]) {
                values.set(key, fields[key].value || defaults[key]);
            }
        }
        restarting = true;
        settings.querySelectorAll("button").forEach(button => button.disabled = true);
        controls();
        try {
            const result = await Gateway.post(base, values);
            if (await Gateway.waitForRestart(result, $("settings-message"))) return;
        } catch (error) {
            say("settings-message", error.message, "error");
        }
        restarting = false;
        controls();
        settings.querySelectorAll("button").forEach(button => button.disabled = false);
    };

    function functionChanged() {
        const fc = +test.function.value;
        const write = fc >= 5;
        const single = fc === 5 || fc === 6;
        const coils = fc === 5 || fc === 15;
        test.count.max = fc <= 2 ? 2000 : fc <= 4 ? 125 : single ? 1 : coils ? 1968 : 123;
        test.count.readOnly = single;
        test.count.value = single ? 1 : write ? 2 : fc <= 2 ? 8 : 2;
        test.values.value = "";
        test.values.required = write;
        $("write-row").hidden = !write;
        $("send").dataset.write = write ? "yes" : "no";
        $("send").textContent = write ? "Review write" : "Send request";
        $("query-hint").textContent = write
            ? (coils ? "Enter 0 or 1 for each coil." : "Enter an integer from 0 to 65535 for each register.") +
              (single ? "" : " Separate values with commas.")
            : "Addresses start at 0." + (fc >= 3 ? " Read two registers for one 32-bit value." : "");
    }

    test.function.onchange = functionChanged;
    manual.onsubmit = async event => {
        event.preventDefault();
        if (sending || restarting || !state) return;
        const data = Gateway.formValues(manual);
        const fc = +test.function.value;
        if (fc > 4) {
            const target = config.inverse ? "TCP " + config.targetIp + ", unit " + config.targetUnit : "RTU unit " + test.unit.value;
            const prompt = "Write to " + target + " at address " + test.address.value +
                "?\n" + test.function.selectedOptions[0].textContent + "\nValues  " + test.values.value +
                "\n\nThis can change equipment outputs.";
            if (!window.confirm(prompt)) return;
            data.set("confirm", "write");
        }
        sending = true;
        waitingFor = state.manual?.id || 0;
        controls();
        try {
            say("command-message", "Waiting for a response…");
            await Gateway.post(base + "/request", data);
            test.values.value = "";
        } catch (error) {
            waitingFor = null;
            say("command-message", error.message, "error");
        } finally {
            sending = false;
            controls();
            refresh();
        }
    };

    const byte = (hex, i) => parseInt(hex.slice(i * 2, i * 2 + 2), 16);
    const word = (hex, i) => byte(hex, i) * 256 + byte(hex, i + 1);
    const hexByte = n => (n & 255).toString(16).padStart(2, "0").toUpperCase();

    function hexFrame(data, crc) {
        if (!data) return "–";
        const suffix = crc == null ? "" : hexByte(crc) + hexByte(crc >> 8);
        return (data + suffix).match(/../g).join(" ");
    }

    function decoded(t, format = "words") {
        const a = t.reply;
        const fc = byte(t.request, 1);
        if (!a) return t.result;
        if (byte(a, 1) & 128) {
            const code = byte(a, 2);
            const reason = { 1: "Illegal function", 2: "Illegal address", 3: "Illegal value",
                4: "Device failure", 5: "Acknowledged", 6: "Device busy", 10: "Path unavailable",
                11: "No target response" };
            return t.result + " · 0x" + hexByte(code) + " " + (reason[code] || "");
        }
        if (format === "raw") return hexFrame(a, t.replyCrc);
        if (fc === 1 || fc === 2) {
            return Array.from({length: word(t.request, 4)}, (_, i) =>
                byte(a, 3 + (i >> 3)) >> (i % 8) & 1).join(", ");
        }
        if (fc === 3 || fc === 4) {
            const values = [];
            const count = byte(a, 2) / 2;
            const pair = ["float", "swap", "double"].includes(format);
            const buffer = new DataView(new ArrayBuffer(4));
            for (let i = 0; i < count; i++) {
                const n = word(a, 3 + 2 * i);
                if (pair && i + 1 < count) {
                    const next = word(a, 3 + 2 * ++i);
                    buffer.setUint16(0, format === "swap" ? next : n);
                    buffer.setUint16(2, format === "swap" ? n : next);
                    values.push(format === "double" ? buffer.getUint32(0) : Number(buffer.getFloat32(0).toPrecision(7)));
                } else {
                    values.push(format === "signed" && n >= 32768 ? n - 65536 : n);
                }
            }
            return values.join(", ");
        }
        return [5, 6, 15, 16].includes(fc) ? "Write confirmed" : hexFrame(a);
    }

    function describeRequest(q) {
        const fc = byte(q, 1);
        if (![1, 2, 3, 4, 5, 6, 15, 16].includes(fc) || q.length < 12) return hexFrame(q);
        const value = word(q, 4);
        const prefix = "Addr " + word(q, 2);
        if (fc === 5 || fc === 6) return prefix + " ← " + (fc === 5 ? (value ? "ON" : "OFF") : value);
        return prefix + " × " + value;
    }

    function renderTest() {
        const t = lastTest;
        $("test-result").hidden = !t;
        if (!t) return;
        const fc = byte(t.request, 1);
        const good = t.result === "OK";
        $("test-result").dataset.tone = good ? "ok" : "error";
        $("test-summary").textContent = "Last test · Unit " + byte(t.request, 0) + " · FC" +
            String(fc).padStart(2, "0") + " · " + describeRequest(t.request) + " · " + t.ms + " ms";
        $("format").hidden = !good || (fc !== 3 && fc !== 4);
        const oneWord = word(t.request, 4) === 1;
        if (oneWord && ["float", "swap", "double"].includes($("format").value)) $("format").value = "words";
        $("test-values").textContent = decoded(t, $("format").hidden ? "words" : $("format").value);
    }
    $("format").onchange = renderTest;

    function renderLog() {
        const hex = $("mode").value === "hex";
        const body = $("traffic");
        body.replaceChildren();
        body.classList.toggle("mb-hex", hex);
        $("empty-log").hidden = log.length > 0;
        for (const t of log) {
            const row = body.insertRow();
            const from = t.from === "TCP" ? t.from + " #" + t.tx : t.from;
            const values = [time(t.at / 1000), from, byte(t.request, 0), "FC" + String(byte(t.request, 1)).padStart(2, "0"),
                hex ? hexFrame(t.request, t.requestCrc) : describeRequest(t.request),
                hex ? hexFrame(t.reply, t.replyCrc) + " · " + t.result : decoded(t), t.ms + " ms"];
            values.forEach((v, i) => {
                const cell = row.insertCell();
                cell.textContent = v;
                if (i === 5 && t.result !== "OK") cell.className = "mb-failed";
            });
        }
        say("log-message", paused ? "Log display paused. Forwarding and counters remain active."
            : hex ? "Unit and PDU. RTU checksums are included for serial requests and replies in TCP to RTU mode." : "");
    }

    function showScan(open) {
        scan.hidden = !open;
        $("discovery").setAttribute("aria-expanded", String(open));
        $("discovery").textContent = open ? "Close scan" : "Scan bus";
    }

    $("discovery").onclick = () => showScan(scan.hidden);
    scan.onsubmit = async event => {
        event.preventDefault();
        if (!state || sending) return;
        const data = Gateway.formValues(scan);
        data.set("action", state.scan ? "stop" : "scan");
        sending = true;
        controls();
        try {
            await post("/control", data);
            say("command-message", "");
        } catch (error) {
            say("command-message", error.message, "error");
        } finally {
            sending = false;
            controls();
            refresh();
        }
    };
    $("mode").onchange = renderLog;
    $("pause").onclick = () => {
        paused = !paused;
        $("pause").textContent = paused ? "Resume" : "Pause";
        if (!paused && state) log = state.log;
        renderLog();
    };
    $("clear").onclick = async () => {
        if (!window.confirm("Clear all monitor entries, the test result and the counters?")) return;
        try {
            await post("/control", {action: "clear"});
            log = [];
            lastLog = -1;
            renderLog();
            refresh();
        } catch (error) {
            say("log-message", error.message, "error");
        }
    };

    function controls() {
        const busy = sending || restarting || !state?.ready;
        const scanning = !!state?.scan;
        $("send").disabled = busy || scanning || state?.pending || waitingFor !== null;
        $("discovery").hidden = !!config?.inverse;
        $("discovery").disabled = busy || scanning;
        $("scan-button").disabled = busy || state?.pending;
        $("scan-button").textContent = scanning ? "Stop scan" : "Start scan";
        scan.elements.first.readOnly = scan.elements.last.readOnly = scanning;
        $("clear").disabled = busy || state?.pending || scanning;
        $("apply").disabled = restarting || scanning || !!state?.pending;
    }

    function display(s) {
        const scanning = !!s.scan;
        const stopped = state?.scan && !scanning;
        state = s;
        const problem = !s.ready || (config.enabled && !config.inverse && !s.listening);
        const title = !s.ready ? "RS485 unavailable" : !config.enabled ? "Forwarding off"
            : problem ? "TCP port unavailable" : scanning ? "Scanning" : "Active";
        say("run-state", title, problem ? "error" : config.enabled ? "ok" : "");
        $("route").textContent = config.inverse ? "Modbus RTU → Modbus TCP" : "Modbus TCP → Modbus RTU";
        const tcp = config.inverse
            ? "Unit " + config.localUnit + " → " + config.targetIp + ":" + config.targetPort + " / Unit " + config.targetUnit
            : "Port " + config.port + " · " + s.clients + (s.clients === 1 ? " TCP client" : " TCP clients");
        $("route-info").textContent = tcp + " · RS485 · " + config.baud + " baud · 8" + config.parity +
            (config.stop || " Auto") + " · " + config.timeout + " ms timeout";
        for (const [id, value] of Object.entries({ok: s.success, timeouts: s.timeout, exceptions: s.exceptions, errors: s.errors})) {
            say(id, String(value), value && id !== "ok" ? "error" : "");
        }
        $("responding").textContent = ranges(s.responding);
        $("missing").textContent = ranges(s.missing);
        const signal = s.txBytes && s.txEdges != null && !s.busy && !s.rxBytes
            ? " · Last request · " + s.txEdges + " TX / " + s.rxEdges + " RX falling edges" : "";
        $("diagnostics").textContent = "RS485 · TX " + s.txBytes + " B · RX " + s.rxBytes + " B · " + s.badFrames +
            " frame errors · " + (config.gapUs / 1000).toFixed(2) + " ms inter-frame gap" + signal;
        $("line-warning").textContent = s.idleLow ? "Low idle level detected. Check RS485 polarity and wiring."
            : s.txBytes && !s.rxBytes && s.timeout ? "No bytes received. Check the unit ID, serial settings and RS485 wiring." : "";
        $("runtime").textContent = "Uptime " + time(s.uptime) + " · Last reset – " + s.reset;
        if (scanning) {
            showScan(true);
            $("scan-status").textContent = "Reading unit " + s.scan + " of " + s.end;
            $("scan-progress").max = s.end;
            $("scan-progress").value = s.scan - 1;
        } else if (stopped) $("scan-status").textContent = "Scan ended";
        $("scan-progress").hidden = !scanning;
        if (waitingFor !== null && !sending && !s.pending && s.manual && s.manual.id !== waitingFor) {
            waitingFor = null;
            say("command-message", "");
        }
        controls();
        if (lastTest?.id !== s.manual?.id) {
            lastTest = s.manual;
            renderTest();
        }
        const newest = s.log[0]?.id || 0;
        if (!paused && newest !== lastLog) {
            lastLog = newest;
            log = s.log;
            renderLog();
        }
    }

    async function refresh() {
        if (polling || restarting || document.hidden) return;
        polling = true;
        const controller = new AbortController();
        const timer = setTimeout(() => controller.abort(), 5500);
        const fetchData = path => Gateway.api(base + path, {signal: controller.signal});
        try {
            const s = await fetchData("/status");
            if (!Array.isArray(s.log)) throw new Error("Install the matching Modbus firmware in System.");
            if (!config || s.uptime < state?.uptime) {
                config = await fetchData("");
                $("edit").disabled = false;
                toggleSettings(false);
                test.unit.readOnly = Boolean(config.inverse);
                if (config.inverse) test.unit.value = config.localUnit;
                showScan(false);
                waitingFor = null;
                lastTest = undefined;
                lastLog = -1;
                renderTest();
            }
            display(s);
            say("mb-error", "");
        } catch (error) {
            say("run-state", "Offline", "error");
            say("mb-error", error.message, "error");
            $("send").disabled = $("scan-button").disabled = true;
        } finally {
            clearTimeout(timer);
            polling = false;
        }
    }

    functionChanged();
    refresh();
    setInterval(refresh, 2000);
    document.addEventListener("visibilitychange", refresh);
})();
