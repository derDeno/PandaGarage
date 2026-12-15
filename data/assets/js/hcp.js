// The Info page is also usable with an older firmware or an unreachable board.
document.addEventListener("DOMContentLoaded", async () => {
    const root = document.getElementById("hcp-diagnostics");
    if (!root) return;
    await translationsReady;
    const t = key => translateString("hcp-" + key);
    const add = (parent, tag, classes, text = "") => {
        const node = document.createElement(tag);
        node.className = classes;
        node.textContent = text;
        parent.appendChild(node);
        return node;
    };
    const header = add(root, "div", "d-flex flex-wrap gap-2 align-items-center justify-content-between mb-3");
    add(header, "h4", "card-title mb-0", t("title"));
    const badge = add(header, "span", "badge text-bg-secondary text-wrap", "…");
    badge.setAttribute("role", "status");
    const grid = add(root, "div", "row gx-0 gy-3");
    const ages = ["lastByteMs", "lastFrameMs", "lastStatusMs", "lastPollMs", "lastScanMs", "lastRecoveryMs"];
    const counters = ["crcErrors", "uartErrors", "malformedFrames", "recoveries", "expiredCommands", "rejectedCommands"];
    const values = {};
    const product = ["driveModel", "driveArticleNumber", "driveRevision"];
    const drive = [...product, "driveFirmware", "driveSerial", "profile", "address", "driveFlags", "lastPause"];
    const timing = ["responseUs", "maxResponseUs", "over10ms", "over20ms", "over50ms", "droppedReplies", "losses"];
    const extended = [];
    for (const [heading, fields] of [["drive", drive], ["timing", timing], ["activity", ages], ["sinceBoot", counters]]) {
        const col = add(grid, "div", "col-12 col-lg-6 " + (fields === ages || fields === drive ? "pe-lg-4" : "ps-lg-4"));
        if (fields === drive || fields === timing) {
            col.hidden = true;
            extended.push(col);
        }
        add(col, "h6", "text-body-secondary mb-1", t(heading));
        const list = add(col, "dl", "mb-0");
        for (const field of fields) {
            const serial = field === "driveSerial";
            const wide = serial || field === "driveModel";
            const row = add(list, "div", "d-flex justify-content-between py-2 border-bottom " +
                (wide ? "flex-column flex-sm-row gap-sm-2" : "gap-2"));
            add(row, "dt", "fw-normal", field.startsWith("over") ? "> " + field.slice(4, -2) + " ms" : t(field));
            const value = add(row, "dd", "text-break mb-0 " +
                (serial ? "text-sm-end fw-normal" : "text-end fw-semibold"), "—");
            value.style.fontVariantNumeric = "tabular-nums";
            if (field === "driveModel") value.className = "text-break mb-0 text-sm-end fw-semibold";
            values[field] = value;
        }
    }
    const hint = add(extended[0], "p", "small text-body-secondary mt-2 mb-0", t("hint"));
    const faults = add(root, "details", "mt-3");
    faults.id = "hcp-faults";
    faults.hidden = true;
    const faultTitle = add(faults, "summary", "fw-semibold");
    const controls = add(faults, "div", "mt-3");
    const readFaults = add(controls, "button", "btn btn-sm btn-outline-primary", t("faultRead"));
    readFaults.id = "hcp-read-faults";
    readFaults.type = "button";
    readFaults.disabled = true;
    const faultState = add(controls, "div", "small text-body-secondary mt-2");
    faultState.setAttribute("role", "status");
    const faultError = add(controls, "div", "small text-danger");
    faultError.setAttribute("role", "alert");
    const faultNote = add(faults, "p", "small text-body-secondary my-2");
    const faultList = add(faults, "ol", "list-unstyled mb-0");
    let lastList, readingFaults = false;
    function showFaults(data) {
        const fresh = data.ready && data.statusFresh;
        hint.hidden = !data.profile || data.activeFaultCode === undefined && !data.actuatorHint;
        hint.textContent = t(!fresh ? "offline" : data.actuatorHint ? "faultHint" : "noFaultHint");
        hint.classList.toggle("text-warning-emphasis", Boolean(fresh && data.actuatorHint));
        hint.classList.toggle("text-body-secondary", !fresh || !data.actuatorHint);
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
        faultNote.textContent = history.ageMs == null ? t("faultWait") :
            !rows.length ? t("faultEmpty") + " · " + t("faultAge").replace("{age}", age(history.ageMs)) :
            t("faultAge").replace("{age}", age(history.ageMs)) + " · " + t("faultSource");
        const stamp = JSON.stringify(rows);
        if (stamp === lastList) return;
        lastList = stamp;
        faultList.replaceChildren();
        const byte = n => n.toString(16).toUpperCase().padStart(2, "0");
        for (const record of rows) {
            const row = add(faultList, "li", "border-top py-2");
            row.dataset.slot = record.slot;
            const line = add(row, "div", "d-flex flex-wrap gap-2 justify-content-between align-items-center");
            const code = byte(record.code);
            const codes = add(line, "span", "d-flex align-items-center gap-2");
            add(codes, "span", "badge text-bg-secondary", t("faultCode") + " " + code);
            add(codes, "span", "small text-body-secondary", t("faultDetail") + " " + byte(record.detail));
            const when = add(line, "time", "small text-body-secondary");
            // The drive reports local calendar fields, with no timezone.
            if (record.driveTime) {
                when.dateTime = record.driveTime;
                when.textContent = record.driveTime.replace("T", " ");
            } else when.textContent = "—";
            add(row, "div", "mt-1", t([3, 4, 5, 7].includes(record.code) ? "fault" + code : "faultUnknown"));
        }
    }
    const readout = add(extended[0], "div", "mt-3");
    readout.hidden = true;
    const reread = add(readout, "button", "btn btn-sm btn-outline-primary", t("refresh"));
    reread.id = "hcp-refresh";
    reread.type = "button";
    const note = add(readout, "div", "small text-body-secondary mt-2");
    note.setAttribute("role", "status");
    const error = add(readout, "div", "small text-danger");
    error.setAttribute("role", "alert");
    const trace = add(root, "details", "mt-3");
    trace.hidden = true;
    const title = add(trace, "summary", "fw-semibold", t("identity"));
    const traceInfo = add(trace, "div", "small text-body-secondary my-2 d-flex flex-wrap column-gap-3");
    const log = add(add(trace, "div", "table-responsive"), "table", "table table-sm small mb-0");
    const labels = add(add(log, "thead", ""), "tr", "");
    for (const label of ["ms", "HCP2", "#", "Bytes", t("result")]) add(labels, "th", "", label);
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
            add(sourceField, "span", "d-block small fw-normal " +
                (cached ? "text-warning-emphasis" : "text-success"), t(cached ? "cached" : "live"));
        }
        reread.disabled = posting || readingFaults || !q.canRefresh;
        const state = q.phase === "serial" ? (q.hasFirstPart ? "partial" : "readingSN") :
            q.phase === "firmware" ? "readingFW" : !data.ready ? "offline" :
            data.driveSerialSource !== "live" ? "missingSN" :
            !data.driveSerialStored ? "notStored" : "readOK";
        note.textContent = t(state);
        title.textContent = t("identity") + " · " + t("drop") + " " + q.rejected;
        traceInfo.replaceChildren();
        add(traceInfo, "span", "", t("requests") + " " + q.serialRequests + " / " + q.firmwareRequests);
        add(traceInfo, "span", "", t("received") + " " + q.serialFrames + " / " + q.firmwareFrames);
        const stamp = JSON.stringify(q.events);
        if (stamp === previousTrace) return;
        previousTrace = stamp;
        entries.replaceChildren();
        for (const event of q.events) {
            const row = add(entries, "tr", "");
            const payload = event.result !== "request" && event.result !== "timeout";
            const fields = [event.ms, event.sub === 12 ? "SN" : "FW", payload ? event.counter : "—",
                payload ? event.length : "—", t(event.result === "timeout" ? "noReply" : event.result)];
            for (const value of fields) add(row, "td", "", value);
        }
    }
    async function startRead(button, path, message, status, pendingText) {
        if (posting || button.disabled) return;
        posting = reread.disabled = readFaults.disabled = true;
        message.textContent = "";
        const token = localStorage.getItem("token");
        const abort = new AbortController();
        const limit = setTimeout(() => abort.abort(), 5000);
        try {
            const response = await fetch("/api/hcp/" + path, {
                method: "POST", headers: token ? {Authorization: token} : {}, signal: abort.signal
            });
            if (response.status !== 202) throw Error();
            status.hidden = false;
            status.textContent = pendingText;
        } catch {
            message.textContent = t("readFailed");
        } finally {
            clearTimeout(limit);
            posting = false;
            refresh();
        }
    }
    reread.addEventListener("click", () =>
        startRead(reread, "identity", error, note, t("readingSN")));
    readFaults.addEventListener("click", () =>
        startRead(readFaults, "faults", faultError, faultState, t("faultReading").replace("{n}", 0)));
    const history = add(root, "details", "mt-3");
    history.hidden = true;
    const summary = add(history, "summary", "fw-semibold");
    const table = add(add(history, "div", "table-responsive"), "table", "table table-sm text-end text-nowrap mb-0");
    const head = add(add(table, "thead", ""), "tr", "");
    for (const label of ["s", t("status"), t("polls"), "Max µs", "CRC", "UART", t("invalid"), t("drop")])
        add(head, "th", "", label);
    const body = add(table, "tbody", "");
    function showDiagnostics(data) {
        showFaults(data);
        for (const col of extended) col.hidden = !data.profile;
        history.hidden = !data.beforeLoss?.length;
        if (!data.profile) {
            readout.hidden = trace.hidden = true;
            return;
        }
        const hex = (v, n) => "0x" + v.toString(16).toUpperCase().padStart(n, "0");
        values.profile.textContent = data.profile === "gateway" ? "IoT Gateway (0x2E)" : "UAP 1 (0x05)";
        values.address.textContent = hex(data.address, 2);
        // Earlier firmware and anonymous responses omit the product fields.
        for (const field of product) {
            const row = values[field].parentElement;
            row.hidden = data[field] === undefined;
            row.classList.toggle("d-flex", !row.hidden);
            const unknown = field === "driveModel" && data.driveSerial;
            values[field].textContent = data[field] || (unknown ? t("modelUnknown") : "—");
        }
        values.driveFirmware.textContent = data.driveFirmware || "—";
        const serial = data.driveSerial || "—";
        const revision = /B[0-9]+$/i.exec(serial);
        values.driveSerial.textContent = revision ? serial.slice(0, revision.index) : serial;
        if (revision) add(values.driveSerial, "strong", "fw-bold text-nowrap", revision[0]);
        values.driveFlags.textContent = data.driveFlags == null ? "—" : hex(data.driveFlags, 4);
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
    const footer = add(root, "div", "d-flex flex-wrap justify-content-between mt-3 gap-2 small text-body-secondary");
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
        const abort = new AbortController();
        const timeout = setTimeout(() => abort.abort(), 4000);
        try {
            const token = localStorage.getItem("token");
            const headers = token ? {Authorization: token} : {};
            const response = await fetch("/api/hcp", {headers, cache: "no-store", signal: abort.signal});
            if (!response.ok) throw Error();
            const data = await response.json();
            if (!["ok", "no_rx", "no_frame", "no_status", "no_poll"].includes(data.state)) throw Error();
            badge.className = "badge text-wrap " + (data.ready ? "text-bg-success" : "text-bg-warning");
            badge.textContent = t(data.state);
            for (const key of ages) values[key].textContent = age(data[key]);
            for (const key of counters) values[key].textContent = data[key];
            showDiagnostics(data);
            queue.textContent = t(data.pending ? "pending" : "empty");
            update.textContent = t("updated") + " " + new Date().toLocaleTimeString();
        } catch {
            readingFaults = false;
            badge.className = "badge text-bg-danger text-wrap";
            badge.textContent = t("unavailable");
            for (const node of Object.values(values)) node.textContent = "—";
            hint.hidden = faults.hidden = history.hidden = readout.hidden = trace.hidden = true;
            queue.textContent = "";
        } finally {
            clearTimeout(timeout);
            loading = false;
            if (!document.hidden) timer = setTimeout(refresh, readingFaults ? 400 : 2000);
        }
    }
    document.addEventListener("visibilitychange", refresh);
    refresh();
});
