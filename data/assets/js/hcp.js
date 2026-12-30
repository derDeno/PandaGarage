"use strict";

async function deviceInfo() {
    const target = $("info");
    try {
        const data = await getData("info");
        const minutes = Math.floor(data.uptime / 60000);
        const uptime = Math.floor(minutes / 1440) + " d " + Math.floor(minutes / 60) % 24 + " h " + minutes % 60 + " min";
        const date = data.time ? new Date(data.time * 1000).toLocaleString(language) : null;
        const groups = [
            {"device-name":data.name || data.hostname, hostname:data.mdnsHostname || data.hostname || null,
             "wifi-strength":data.rssi + " dBm", ip:data.ip, mac:data.mac,
             uptime, "local-time":date, "restart-reason":data.restartReason},
            {"version-fw":data.version_fw, "version-hw":data.version_hw, serial:data.sn,
             target:data.target, idf:data.idfVersion, "boot-id":data.bootId?.toString(),
             heap:data.freeHeap != null ? data.freeHeap + " B" : undefined,
             "min-heap":data.minimumFreeHeap != null ? data.minimumFreeHeap + " B" : undefined}
        ];
        for (const fields of groups) {
            const list = document.createElement("dl");
            for (const [key, value] of Object.entries(fields)) {
                if (value === undefined) continue;
                const row = document.createElement("div");
                const title = document.createElement("dt");
                title.textContent = t("text-" + key);
                const field = document.createElement("dd");
                field.textContent = value || "—";
                if (key === "serial" && value) {
                    const link = document.createElement("a");
                    link.href = "https://derdeno.github.io/PandaGarage/serialnumber/?sn=" + encodeURIComponent(value);
                    link.textContent = t("verify");
                    field.append(" ", link);
                }
                row.append(title, field);
                list.append(row);
            }
            target.append(list);
        }
    } catch { target.textContent = t("request-failed"); }
    finally { target.classList.remove("busy"); }
}

ready.then(ok => {
    if (!ok) return;
    deviceInfo();
    const root = $("hcp-diagnostics");
    const t = key => strings["hcp-" + key] || key;
    const add = (parent, tag, classes, text = "") => {
        const node = document.createElement(tag);
        node.className = classes;
        node.textContent = text;
        parent.appendChild(node);
        return node;
    };
    const header = add(root, "div", "inline");
    add(header, "h2", "", t("title"));
    const badgeStyle = "badge ";
    const badge = add(header, "span", badgeStyle + "muted", "…");
    badge.setAttribute("role", "status");
    const toggle = add(header, "div", "switch expert");
    const expert = add(toggle, "input", "");
    expert.type = "checkbox";
    expert.id = "hcp-expert-mode";
    expert.setAttribute("role", "switch");
    add(toggle, "label", "", t("expertMode")).htmlFor = expert.id;
    expert.addEventListener("change", () => {
        root.classList.toggle("show-expert", expert.checked);
        refresh();
    });

    const autoRefresh = add(root, "p", "hcp-expert-only small muted");
    autoRefresh.id = "hcp-auto-refresh";
    autoRefresh.hidden = true;
    const overview = add(root, "div", "grid");
    overview.hidden = true;
    const grid = add(root, "div", "hcp-expert-only grid");
    const ages = ["lastByteMs", "lastFrameMs", "lastStatusMs", "lastObservedPollMs", "lastPollMs", "lastReplyMs", "lastScanMs", "lastRecoveryMs"];
    const counters = ["crcErrors", "uartErrors", "malformedFrames", "recoveries", "expiredCommands", "rejectedCommands"];
    const values = {};
    const product = ["driveModel", "driveArticleNumber", "driveRevision"];
    const drive = [...product, "driveSerial", "driveFirmware"];
    const bus = ["profile", "address", "lastPause"];
    const timing = ["responseUs", "maxResponseUs", "over10ms", "over20ms", "over50ms", "droppedReplies", "losses"];
    function column(parent, heading, fields) {
        const col = add(parent, "div", "facts");
        add(col, "h3", "", t(heading));
        if (!fields) return col;
        const list = add(col, "dl", "");
        for (const field of fields) {
            const row = add(list, "div", "");
            add(row, "dt", "", field.startsWith("over") ? "> " + field.slice(4, -2) + " ms" : t(field));
            values[field] = add(row, "dd", "", "—");
        }
        return col;
    }
    const driveColumn = column(overview, "drive", drive);
    values.driveArticleNumber.parentElement.classList.add("hcp-expert-only");
    const operation = column(overview, "operation");
    const busColumn = column(grid, "bus", bus);
    const timingColumn = column(grid, "timing", timing);
    busColumn.hidden = timingColumn.hidden = true;
    column(grid, "activity", ages);
    column(grid, "sinceBoot", counters);

    const statistics = add(operation, "div", "");
    statistics.id = "hcp-statistics";
    statistics.hidden = true;
    function statisticRow(label) {
        const row = add(statistics, "div", "fact");
        add(row, "span", "", t(label));
        const value = add(row, "span", "bold", "—");
        value.style.fontVariantNumeric = "tabular-nums";
        return value;
    }
    const cycles = statisticRow("doorCycles");
    const hours = statisticRow("operatingHours");
    const statsDetails = add(statistics, "div", "hcp-expert-only");
    const statsControls = add(statsDetails, "div", "inline space");
    const readStats = add(statsControls, "button", "", t("statsRead"));
    readStats.id = "hcp-read-statistics";
    readStats.type = "button";
    readStats.disabled = true;
    const statsAge = add(statsControls, "small", "muted");
    const statsState = add(statsDetails, "div", "small muted space");
    statsState.setAttribute("role", "status");
    const statsError = add(statsDetails, "div", "small danger");
    statsError.setAttribute("role", "alert");
    const locale = language;
    const number = new Intl.NumberFormat(locale);
    const driveDate = new Intl.DateTimeFormat(locale, {
        day: "2-digit", month: "2-digit", year: "numeric", timeZone: "UTC"
    });
    function showDriveTime(node, driveTime) {
        if (!driveTime) {
            node.removeAttribute("datetime");
            node.textContent = "—";
            return;
        }
        // Keep the drive's local clock and calendar day independent of the browser time zone.
        const [day, time] = driveTime.split("T");
        node.dateTime = driveTime;
        node.textContent = time + " " + driveDate.format(new Date(day + "T00:00:00Z"));
    }

    let readingStats = false;
    function showStatistics(data) {
        const sample = data.driveStatistics;
        readingStats = sample?.phase === "reading";
        statistics.hidden = !sample?.supported;
        if (statistics.hidden) return;
        const valid = Number.isInteger(sample.doorCycles) && Number.isInteger(sample.operatingHours);
        cycles.textContent = valid ? number.format(sample.doorCycles) : "—";
        hours.textContent = valid ? number.format(sample.operatingHours) + " h" : "—";
        readStats.disabled = posting || readingStats || !data.ready || !data.statusFresh || !sample.canRead;
        statsAge.textContent = sample.ageMs == null ? "" : t("faultAge").replace("{age}", age(sample.ageMs));
        statsState.textContent = readingStats ? t("statsReading") :
            !posting && readStats.disabled ? t("faultBusy") : "";
        statsState.hidden = !statsState.textContent;
        if (!posting && sample.phase === "failed") statsError.textContent = t("statsFailed");
        else if (statsError.textContent === t("statsFailed")) statsError.textContent = "";
    }
    const clock = add(operation, "div", "fact-time");
    clock.hidden = true;
    const clockRow = add(clock, "div", "actions");
    add(clockRow, "span", "", t("driveClock"));
    const clockValue = add(clockRow, "time", "bold", "—");
    clockValue.style.fontVariantNumeric = "tabular-nums";
    const clockDetails = add(clock, "div", "hcp-expert-only");
    const clockControls = add(clockDetails, "div", "inline space");
    const readClock = add(clockControls, "button", "", t("clockRead"));
    readClock.id = "hcp-read-clock";
    readClock.type = "button";
    readClock.disabled = true;
    const clockAge = add(clockControls, "small", "muted");
    const clockState = add(clockDetails, "div", "small muted space");
    clockState.setAttribute("role", "status");
    const clockError = add(clockDetails, "div", "small danger");
    clockError.setAttribute("role", "alert");
    let readingClock = false;
    function showClock(data) {
        const sample = data.driveClock;
        readingClock = sample?.phase === "reading";
        clock.hidden = !sample?.supported;
        if (clock.hidden) return;
        readClock.disabled = posting || readingClock || !data.ready || !data.statusFresh || !sample.canRead;
        showDriveTime(clockValue, sample.driveTime);
        clockAge.textContent = sample.ageMs == null ? "" : t("faultAge").replace("{age}", age(sample.ageMs));
        clockState.textContent = readingClock ? t("clockReading") :
            !posting && readClock.disabled ? t("faultBusy") : "";
        clockState.hidden = !clockState.textContent;
        if (!posting && sample.phase === "failed") clockError.textContent = t("clockFailed");
        else if (clockError.textContent === t("clockFailed")) clockError.textContent = "";
    }
    const hint = add(busColumn, "p", "small muted space", t("hint"));
    const faults = add(root, "details", "space");
    faults.id = "hcp-faults";
    faults.hidden = true;
    const faultTitle = add(faults, "summary", "bold");
    const controls = add(faults, "div", "space");
    const readFaults = add(controls, "button", "", t("faultRead"));
    readFaults.id = "hcp-read-faults";
    readFaults.type = "button";
    readFaults.disabled = true;
    const faultState = add(controls, "div", "small muted space");
    faultState.setAttribute("role", "status");
    const faultError = add(controls, "div", "small danger");
    faultError.setAttribute("role", "alert");
    const faultNote = add(faults, "p", "small muted space");
    const faultList = add(faults, "ol", "");
    let openHistory = location.hash === "#hcp-faults";
    let lastList, readingFaults = false;
    function showFaults(data) {
        const fresh = data.ready && data.statusFresh;
        hint.hidden = !data.profile || data.activeFaultCode === undefined && !data.actuatorHint;
        hint.textContent = t(!fresh ? "offline" : data.actuatorHint ? "faultHint" : "noFaultHint");
        hint.classList.toggle("warning", Boolean(fresh && data.actuatorHint));
        hint.classList.toggle("muted", !fresh || !data.actuatorHint);
        const history = data.faultHistory;
        readingFaults = history?.phase === "reading";
        faults.hidden = !Array.isArray(history?.entries);
        if (faults.hidden) return;
        controls.hidden = typeof history.canRead !== "boolean";
        readFaults.disabled = posting || readingFaults || !fresh || !history.canRead;
        faultState.textContent = readingFaults ? t("faultReading").replace("{n}", history.received) :
            !history.supported ? t("faultUnsupported") :
            !history.canRead || !fresh ? t("faultBusy") : "";
        faultState.hidden = !faultState.textContent;
        if (!posting && history.phase === "failed") faultError.textContent = t("faultFailed");
        else if (faultError.textContent === t("faultFailed")) faultError.textContent = "";
        // Preserve the wire slot. Sort only the display, with missing dates last.
        const rows = [...history.entries].sort((a, b) =>
            (b.driveTime || "").localeCompare(a.driveTime || "") || a.slot - b.slot);
        faultTitle.textContent = t("faults") + (rows.length ? " (" + rows.length + ")" : "");
        if (openHistory) {
            openHistory = false;
            faults.open = true;
            requestAnimationFrame(() => faults.scrollIntoView());
        }
        faultNote.textContent = history.ageMs == null ? t("faultWait") :
            !rows.length ? t("faultEmpty") + " " + t("faultAge").replace("{age}", age(history.ageMs)) :
            t("faultSource").replace("{age}", age(history.ageMs));
        const stamp = JSON.stringify(rows);
        if (stamp === lastList) return;
        lastList = stamp;
        faultList.replaceChildren();
        const byte = n => n.toString(16).toUpperCase().padStart(2, "0");
        for (const record of rows) {
            const row = add(faultList, "li", "fact-time");
            row.dataset.slot = record.slot;
            const line = add(row, "div", "inline");
            const code = byte(record.code);
            const codes = add(line, "span", "inline");
            add(codes, "span", "badge muted", t("faultCode") + " " + code);
            add(codes, "span", "small muted", t("faultDetail") + " " + byte(record.detail));
            const when = add(line, "time", "small muted");
            showDriveTime(when, record.driveTime);
            add(row, "div", "space", t([3, 4, 5, 7].includes(record.code) ? "fault" + code : "faultUnknown"));
        }
    }
    const readout = add(driveColumn, "div", "hcp-expert-only space");
    readout.hidden = true;
    const reread = add(readout, "button", "", t("refresh"));
    reread.id = "hcp-refresh";
    reread.type = "button";
    const note = add(readout, "div", "small muted space");
    note.setAttribute("role", "status");
    const error = add(readout, "div", "small danger");
    error.setAttribute("role", "alert");
    const trace = add(root, "details", "hcp-expert-only space");
    trace.hidden = true;
    const title = add(trace, "summary", "bold", t("identity"));
    const traceInfo = add(trace, "div", "small muted space inline");
    const log = add(add(trace, "div", "table-responsive"), "table", "");
    const labels = add(add(log, "thead", ""), "tr", "");
    for (const label of ["ms", "HCP2", t("result")]) add(labels, "th", "", label);
    const entries = add(log, "tbody", "");
    let posting = false, previousTrace = "";
    function showIdentity(data) {
        const q = data.identity;
        trace.hidden = !q;
        readout.hidden = !q || data.driveSerial === undefined;
        if (!q) return;
        if (data.driveSerial) {
            const cached = data.driveSerialSource === "cached";
            const sourceField = cached && data.driveModel ? values.driveModel : values.driveSerial;
            add(sourceField, "span", "hcp-expert-only sub small " +
                (cached ? "warning" : "online"), t(cached ? "cached" : "live"));
        }
        reread.disabled = posting || readingFaults || !q.canRefresh;
        const state = q.phase === "serial" ? (q.hasFirstPart ? "partial" : "readingSN") :
            q.phase === "firmware" ? "readingFW" : !data.ready ? "offline" :
            data.driveSerialSource !== "live" ? "missingSN" :
            !data.driveSerialStored ? "notStored" : "readOK";
        note.textContent = t(state);
        title.textContent = t("identity") + " (" + t("drop") + " " + q.rejected + ")";
        traceInfo.replaceChildren();
        add(traceInfo, "span", "", t("requests") + " " + q.serialRequests + " / " + q.firmwareRequests);
        add(traceInfo, "span", "", t("received") + " " + q.serialFrames + " / " + q.firmwareFrames);
        const stamp = JSON.stringify(q.events);
        if (stamp === previousTrace) return;
        previousTrace = stamp;
        entries.replaceChildren();
        for (const event of q.events) {
            const row = add(entries, "tr", "");
            const kind = event.kind === "serial" ? "SN" : event.kind === "firmware" ? "FW" : "—";
            const fields = [event.ms, kind, t(event.result === "timeout" ? "noReply" : event.result)];
            for (const value of fields) add(row, "td", "", value);
        }
    }
    async function startRead(button, path, message, status, pendingText) {
        if (posting || button.disabled) return;
        posting = reread.disabled = readFaults.disabled = readClock.disabled = readStats.disabled = true;
        message.textContent = "";
        try {
            const result = JSON.parse(await api("hcp/" + path, null, "POST", 5000));
            if (result.status !== "queued") throw Error();
            status.hidden = false;
            status.textContent = pendingText;
        } catch {
            message.textContent = t("readFailed");
        } finally {
            posting = false;
            refresh();
        }
    }
    reread.addEventListener("click", () =>
        startRead(reread, "identity", error, note, t("readingSN")));
    readStats.addEventListener("click", () =>
        startRead(readStats, "statistics", statsError, statsState, t("statsReading")));
    readClock.addEventListener("click", () =>
        startRead(readClock, "clock", clockError, clockState, t("clockReading")));
    readFaults.addEventListener("click", () =>
        startRead(readFaults, "faults", faultError, faultState, t("faultReading").replace("{n}", 0)));
    const history = add(root, "details", "hcp-expert-only space");
    history.hidden = true;
    const summary = add(history, "summary", "bold");
    const table = add(add(history, "div", "table-responsive"), "table", "");
    const head = add(add(table, "thead", ""), "tr", "");
    for (const label of ["s", t("status"), t("polls"), "Max µs", "CRC", "UART", t("invalid"), t("drop")])
        add(head, "th", "", label);
    const body = add(table, "tbody", "");
    function showDiagnostics(data) {
        const stats = data.driveStatistics?.autoRefreshMinutes;
        const clockMinutes = data.driveClock?.autoRefreshMinutes;
        const faults = data.faultHistory?.autoRefreshMinutes;
        const validInterval = n => Number.isInteger(n) && n > 0;
        if ([stats, clockMinutes, faults].every(validInterval)) {
            autoRefresh.textContent = t("refreshSchedule").replace("{stats}", stats)
                .replace("{clock}", clockMinutes).replace("{faults}", faults);
            autoRefresh.hidden = false;
        } else {
            // Earlier builds reported one shared interval.
            autoRefresh.hidden = !validInterval(data.autoRefreshMinutes);
            if (!autoRefresh.hidden) autoRefresh.textContent = t("autoRefresh").replace("{n}", data.autoRefreshMinutes);
        }
        showStatistics(data);
        showClock(data);
        showFaults(data);
        overview.hidden = busColumn.hidden = timingColumn.hidden = !data.profile;
        operation.hidden = statistics.hidden && clock.hidden;
        history.hidden = !data.beforeLoss?.length;
        if (!data.profile) {
            readout.hidden = trace.hidden = true;
            return;
        }
        values.profile.textContent = data.profile === "gateway" ? "IoT Gateway" : "UAP 1";
        values.address.textContent = "0x" + data.address.toString(16).toUpperCase().padStart(2, "0");
        // Earlier firmware and anonymous responses omit the product fields.
        for (const field of product) {
            const row = values[field].parentElement;
            row.hidden = data[field] === undefined;
            const unknown = field === "driveModel" && data.driveSerial;
            values[field].textContent = data[field] || (unknown ? t("modelUnknown") : "—");
        }
        values.driveFirmware.textContent = data.driveFirmware || "—";
        const serial = data.driveSerial || "—";
        const revision = /B[0-9]+$/i.exec(serial);
        values.driveSerial.textContent = revision ? serial.slice(0, revision.index) : serial;
        if (revision) add(values.driveSerial, "strong", "", revision[0]);
        values.lastPause.textContent = data.lastPause === "idle" ? "—" : t(data.lastPause);
        for (const key of timing) {
            values[key].textContent = key.endsWith("Us") ? (data[key] ? data[key] + " µs" : "—") : data[key];
        }
        showIdentity(data);
        if (history.hidden) return;
        summary.textContent = t("history") + " (" + age(data.lastLossMs) + ")";
        const stamp = data.uptimeMs - data.lastLossMs;
        if (body.dataset.stamp === String(stamp)) return;
        body.dataset.stamp = stamp;
        body.replaceChildren();
        for (const bin of data.beforeLoss) {
            const row = add(body, "tr", "");
            for (const key of ["secondsBefore", "status", "polls", "maxUs", "crc", "uart", "invalid", "dropped"])
                add(row, "td", "", bin[key]);
        }
    }
    const footer = add(root, "div", "hcp-expert-only inline small");
    const queue = add(footer, "span", "");
    const update = add(footer, "span", "");
    function age(ms) {
        if (ms === null) return t("never");
        if (ms < 1000) return ms + " ms";
        const sec = Math.floor(ms / 1000);
        if (sec < 60) return sec + " s";
        if (sec < 3600) return Math.floor(sec / 60) + " min " + sec % 60 + " s";
        return Math.floor(sec / 3600) + " h " + Math.floor(sec / 60) % 60 + " min";
    }
    let timer, loading = false;
    async function refresh() {
        clearTimeout(timer);
        if (document.hidden || loading) return;
        loading = true;
        try {
            const data = await getData("hcp", 4000);
            if (!["ok", "no_rx", "no_frame", "no_status", "no_poll", "no_reply", "late_poll"].includes(data.state)) throw Error();
            badge.className = badgeStyle + (data.ready ? "online" : "warning");
            badge.classList.toggle("hcp-expert-only", Boolean(data.profile && data.ready));
            badge.textContent = t(data.state);
            for (const key of ages) values[key].textContent = age(data[key]);
            for (const key of counters) values[key].textContent = data[key];
            showDiagnostics(data);
            queue.textContent = t(data.pending ? "pending" : "empty");
            update.textContent = t("updated") + " " + new Date().toLocaleTimeString();
        } catch {
            readingStats = readingClock = readingFaults = false;
            badge.className = badgeStyle + "danger";
            badge.textContent = t("unavailable");
            for (const node of Object.values(values)) node.textContent = "—";
            autoRefresh.hidden = true;
            overview.hidden = operation.hidden = hint.hidden = faults.hidden = history.hidden = readout.hidden = trace.hidden = true;
            queue.textContent = "";
        } finally {
            loading = false;
            if (!document.hidden) timer = setTimeout(refresh, readingStats || readingClock || readingFaults ? 500 : expert.checked ? 2500 : 10000);
        }
    }
    document.addEventListener("visibilitychange", refresh);
    refresh();
});
