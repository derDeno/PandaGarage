"use strict";

ready.then(ok => {
    if (!ok) return;
    const garage = $("garage");
    const lamp = $("switch-light");
    const buttons = [...garage.querySelectorAll("button")];
    const connection = $("connection");
    const sensor = {};
    let door, online = false, sending = false, stopping = false;
    let format, source, poll, generation = 0, revision = 0;

    function canSend(action) {
        if (!online || stopping) return false;
        if (action === "stop") return door.stopReady ?? (door.commandReady !== false);
        return !sending && door.commandReady !== false;
    }

    function controls() {
        for (const button of buttons) {
            button.disabled = !canSend(button.dataset.action);
        }
        lamp.disabled = !canSend("light");
    }

    function showDoor(data) {
        door = data;
        const state = typeof data?.state === "string" ? data.state.toLowerCase().replace(/[_\s]+/g, "-") : "";
        const key = "text-door-state-" + (state?.startsWith("opening-") ? "opening" : state);
        online = !!state && state !== "not-connected" && data.statusFresh !== false && !!strings[key];
        const ready = online && data.commandReady !== false;
        connection.className = "connection " + (ready ? "online" : "offline");
        const issue = data?.latePoll ? "hcp-late_poll" : data?.stopReady ? "hcp-no_reply" : "hcp-no_poll";
        connection.textContent = t(ready ? "hcp-ok" : online ? issue : "text-door-state-not-connected");
        const position = online && Number.isFinite(data.position_current) ?
            Math.max(0, Math.min(100, data.position_current)) : null;
        garage.classList.toggle("unknown", position === null);
        $("drive-hint").hidden = !(online && data.statusFresh && data.actuatorHint);
        $("door-status-val").className = $("door-position-val").className = "";
        $("door-status-val").textContent = t(online ? key : "hcp-no_status");
        $("door-position-val").textContent = position === null ? "—" : Math.round(position) + " %";
        if (position !== null) $("door-panels").style.transform = "translateY(" + (-1.4 * position) + "px)";
        lamp.checked = online && data.light === true;
        garage.classList.toggle("lit", lamp.checked);
        controls();
    }

    const metrics = {
        temperature:["title-temp", "°C"], humidity:["title-humidity", "%"],
        pressure:["title-pressure", "hPa"], lux:["illuminance", "lx"],
        co2:["CO₂", "ppm"], eco2:["eCO₂", "ppm"], tvoc:["TVOC", "ppb"], range:["distance", "mm"]
    };
    const external = [
        null, ["AHT10", "temperature", "humidity"], ["SCD40", "co2", "temperature", "humidity"],
        ["SCD41", "co2", "temperature", "humidity"], ["CCS811", "eco2", "tvoc", "temperature"],
        ["VL6180X", "range", "lux"]
    ];
    const internal = ["temperature", "humidity", "pressure", "lux"];
    function renderMetrics(container, fields, values, model = "") {
        const layout = [language, model, ...fields].join();
        if (container.dataset.layout !== layout) {
            container.dataset.layout = layout;
            container.hidden = !fields.length;
            container.replaceChildren();
            for (const field of fields) {
                const card = document.createElement("div");
                card.className = "panel metric";
                const label = document.createElement("div");
                label.append(icon(paths[field] ? field : "device"), (model ? model + " " : "") + t(metrics[field][0]));
                const value = document.createElement("strong");
                value.id = (model ? "ext-" : "dash-") + field;
                card.append(label, value, document.createElement("small"));
                container.append(card);
            }
        }
        fields.forEach((field, i) => {
            const value = values?.[field] ?? (field === "range" ? values?.distance : null);
            const node = container.children[i].children[1];
            node.classList.toggle("skeleton", !values);
            const valid = value != null && value !== "" && Number.isFinite(+value) &&
                (field !== "pressure" || +value > 0) && (field !== "lux" || +value >= 0);
            const text = !values ? "" : valid ? format.format(+value) : "—";
            if (node.textContent !== text) node.textContent = text;
            const unit = field === "temperature" && sensor.tempUnit == 1 && model !== "CCS811" ? "°F" : metrics[field][1];
            node.nextElementSibling.textContent = valid ? unit : "";
        });
    }
    function showSensors(data) {
        Object.assign(sensor, data);
        renderMetrics($("sensor-row"), internal, data ? sensor : null);
        const [model, ...fields] = external[sensor.externalSensor] || [];
        let extra = sensor.extSensorData;
        if (typeof extra === "string") {
            try { extra = JSON.parse(extra); } catch { extra = {}; }
        }
        renderMetrics($("external"), fields.filter(key => !sensor.combineSensors || !internal.includes(key)), extra || {}, model);
    }
    function localize() {
        format = new Intl.NumberFormat(language, {maximumFractionDigits:2, useGrouping:false});
        if (door !== undefined) showDoor(door);
        showSensors(Object.keys(sensor).length ? sensor : null);
    }
    document.addEventListener("translated", localize);
    localize();

    async function send(action, state) {
        if (!canSend(action)) return;
        if (action === "stop") stopping = true;
        else sending = true;
        controls();
        notice();
        try {
            await api("control", state ? {action, state} : {action});
            if (source?.readyState !== 1) schedule(500);
        } catch (error) {
            failed(error);
            schedule(500);
        } finally {
            if (action === "stop") stopping = false;
            else sending = false;
            controls();
        }
    }
    for (const button of buttons) button.onclick = () => send(button.dataset.action);
    lamp.onchange = () => {
        const state = lamp.checked ? "on" : "off";
        lamp.checked = door.light === true;
        send("light", state);
    };

    // SSE carries partial sensor samples. Periodic snapshots also cover silent
    // disconnects and external sensors that don't generate their own events.
    function schedule(delay) {
        clearTimeout(poll);
        if (!document.hidden) poll = setTimeout(snapshot, delay);
    }
    let pending = false;
    async function snapshot() {
        if (pending) return schedule(500);
        pending = true;
        const session = generation;
        const before = revision;
        try {
            const data = await getData("status", 4500);
            if (session !== generation) return;
            if (before === revision) showDoor(data.door || null);
            showSensors(data.sensor || {});
            checkUpdate(data.version_fw);
        } catch {
            if (session !== generation) return;
            if (before === revision) showDoor(null);
            if (!Object.keys(sensor).length) showSensors({});
        } finally {
            pending = false;
            if (session === generation) schedule(source?.readyState === 1 && door ? 20000 : 3000);
        }
    }
    function disconnect() {
        generation++;
        clearTimeout(poll);
        source?.close();
        source = null;
        showDoor(null);
    }
    function connect() {
        if (document.hidden || source) return;
        snapshot();
        if (!window.EventSource) return;
        source = new EventSource("/api/events");
        source.addEventListener("door", event => {
            if (source !== event.target) return;
            try {
                const data = JSON.parse(event.data);
                if (data.door) {
                    revision++;
                    showDoor(data.door);
                }
                if (data.sensor) showSensors(data.sensor);
            } catch { schedule(200); }
        });
        source.onerror = event => {
            if (source !== event.target) return;
            revision++;
            showDoor(null);
            schedule(1000);
        };
    }
    document.addEventListener("visibilitychange", () => document.hidden ? disconnect() : connect());
    window.addEventListener("pagehide", disconnect);
    window.addEventListener("pageshow", event => { if (event.persisted) connect(); });

    let checked = false;
    async function checkUpdate(version) {
        if (!version || checked) return;
        checked = true;
        try {
            let latest = storage.get("otaRelease");
            if (latest === null || Date.now() - Number(storage.get("otaReleaseCheck")) > 86400000) {
                const data = JSON.parse(await request("https://api.github.com/repos/derDeno/PandaGarage/releases/latest", {}, 4000));
                const tag = /^v?(\d+\.\d+\.\d+)$/.exec(data.tag_name)?.[1];
                const available = tag && !data.draft && !data.prerelease && Array.isArray(data.assets) &&
                    data.assets.some(asset => asset?.name === `pandagarage-v${tag}-ota.bin` &&
                        asset.state === "uploaded" && asset.size > 0);
                latest = available ? tag : "";
                storage.set("otaRelease", latest);
                storage.set("otaReleaseCheck", Date.now());
            }
            if (!latest) return;
            const [b, oldPre] = version.replace(/^v/, "").split("-");
            const order = latest.localeCompare(b, "en", {numeric:true});
            $("alert-update").hidden = !(order > 0 || (!order && oldPre));
        } catch { /* Local control remains available without internet. */ }
    }
    connect();
});
