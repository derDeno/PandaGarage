"use strict";

function restarting(message, redirect = true) {
    document.querySelectorAll("main button,main input,main select").forEach(node => node.disabled = true);
    notice((message ? t(message) + " " : "") + t("title-restarting"));
    if (redirect) setTimeout(() => location.replace("/"), 8000);
}

function onHold(button, complete) {
    let frame, input;
    function cancel() {
        cancelAnimationFrame(frame);
        input = undefined;
        button.style.removeProperty("--remaining");
    }
    function start(source) {
        if (input !== undefined || button.disabled) return;
        input = source;
        const startTime = performance.now();
        function advance() {
            const progress = (performance.now() - startTime) / 3000;
            if (button.disabled || document.hidden) return cancel();
            if (progress >= 1) {
                cancel();
                complete();
                return;
            }
            button.style.setProperty("--remaining", (1 - progress) * 100 + "%");
            frame = requestAnimationFrame(advance);
        }
        advance();
    }
    button.onpointerdown = event => {
        if (event.isPrimary && event.button === 0) start(event.pointerId);
    };
    button.onpointermove = event => {
        if (input !== event.pointerId) return;
        // Touch input can stay captured after the finger leaves the button.
        const rect = button.getBoundingClientRect();
        if (event.clientX < rect.left || event.clientX > rect.right ||
            event.clientY < rect.top || event.clientY > rect.bottom) cancel();
    };
    button.onpointerup = button.onpointercancel = button.onpointerleave = button.onlostpointercapture = event => {
        if (input === event.pointerId) cancel();
    };
    button.oncontextmenu = event => event.preventDefault();
    button.onkeydown = event => {
        if (event.key === "Escape") cancel();
        if (event.key !== " " && event.key !== "Enter") return;
        event.preventDefault();
        if (!event.repeat) start(event.key);
    };
    button.onkeyup = event => { if (input === event.key) cancel(); };
    button.onblur = cancel;
    window.addEventListener("blur", cancel);
    document.addEventListener("visibilitychange", cancel);
}

function deviceSettings(fields, data) {
    const hasHcp = !!data.hcpProfile;
    $("hcp-settings").hidden = !hasHcp;
    if (hasHcp) {
        const address = () => fields.hcpProfile.value === "gateway" ? "42" : "2";
        function syncAddress() {
            fields.hcpAddress.disabled = !fields.hcpExpert.checked;
            if (fields.hcpAddress.disabled) fields.hcpAddress.value = address();
        }
        fields.hcpExpert.checked = data.hcpExpert ?? (fields.hcpAddress.value !== address());
        fields.hcpProfile.onchange = fields.hcpExpert.onchange = syncAddress;
        syncAddress();
    }
    $("play").onclick = () => action($("play"), () => api("buzzer/play", {tune:fields.buzzerTune.value}));
    fields.buzzerTune.onchange = () => { $("play").disabled = fields.buzzerTune.value === "0"; };
    fields.buzzerTune.onchange();
    $("diagnose").onclick = () => action($("diagnose"), async () => {
        const {diagnostics} = await import("./diagnostics.js");
        await diagnostics();
    });
}

function setupForm(form, data) {
    const fields = form.elements;
    for (const field of fields) {
        if (!field.name) continue;
        if (field.type === "checkbox") {
            field.checked = !!data[field.name];
            const group = $(field.name);
            if (!group) continue;
            field.onchange = () => {
                group.hidden = !field.checked;
                for (const input of group.querySelectorAll("input,select")) input.disabled = group.hidden;
            };
            field.onchange();
        } else if (data[field.name] != null) {
            field.value = data[field.name];
        }
    }
    if (page === "device") deviceSettings(fields, data);
    form.classList.remove("busy");
    $("btn-save").disabled = false;
    form.onsubmit = async event => {
        event.preventDefault();
        const body = {};
        for (const field of fields) {
            if (!field.name || field.disabled) continue;
            if (field.name.startsWith("hcp") && !data.hcpProfile) continue;
            body[field.name] = field.type === "checkbox" ? field.checked : field.value;
        }
        if (data.hcpProfile) body.hcpAddress = fields.hcpAddress.value;
        $("btn-save").disabled = true;
        try {
            await api("settings/" + page, body);
            if (page === "device" && data.lang !== body.lang) storage.set("lang", body.lang);
            if (page === "security") storage.clearAuth();
            restarting(page === "wifi" ? null : "title-saved-" + page, page !== "wifi");
        } catch (error) {
            $("btn-save").disabled = false;
            failed(error);
        }
    };
}

function setupOta() {
    const forms = [...document.forms];
    const progress = $("progress");
    const bar = progress.querySelector("progress");
    for (const form of forms) {
        const file = form.elements.file;
        const button = form.querySelector("button");
        file.onchange = () => {
            const selected = file.files[0];
            button.disabled = !selected?.size || !/\.bin$/i.test(selected.name);
            notice(button.disabled && selected ? t("invalid-file") : "", true);
        };
        form.onsubmit = async event => {
            event.preventDefault();
            if (button.disabled) return;
            const body = new FormData(form);
            forms.forEach(f => [...f.elements].forEach(field => field.disabled = true));
            notice();
            bar.removeAttribute("value");
            progress.hidden = false;
            const events = window.EventSource && new EventSource("/api/events");
            events?.addEventListener("ota-progress", e => {
                if (Number.isFinite(+e.data)) bar.value = +e.data;
            });
            try {
                // The event stream is shared. Only this upload's HTTP response confirms success.
                await api("ota/" + form.dataset.type, body, "POST", 150000);
                restarting("title-ota-complete");
            } catch {
                forms.forEach(f => {
                    f.elements.file.disabled = false;
                    f.elements.file.onchange();
                });
                notice(t("title-ota-failed"), true);
            } finally {
                events?.close();
                progress.hidden = true;
            }
        };
    }
}

ready.then(async ok => {
    if (!ok) return;
    if (page === "update") return setupOta();
    if (page === "settings") {
        $("btn-logout").onclick = () => {
            storage.clearAuth();
            location.replace("/auth");
        };
    }
    for (const [id, path] of [["btn-restart","restart"], ["reset","reset"], ["ap","settings/ap"]]) {
        const button = $(id);
        if (!button) continue;
        async function run() {
            const confirmed = id === "reset"
                ? await confirmAction(t("btn-reset"), t("text-reset-device-3"), t("text-reset-device-2"))
                : await confirmAction(button.textContent);
            if (!confirmed) return;
            button.disabled = true;
            try {
                await api(path, null);
                if (id === "reset") storage.clearAuth();
                restarting(null, id === "btn-restart");
            } catch (error) {
                button.disabled = false;
                failed(error);
            }
        }
        if (id === "reset") onHold(button, run);
        else button.onclick = run;
    }
    const form = $("settings");
    if (!form) return;
    try {
        setupForm(form, page === "wifi" ? {} : await getData("settings/" + page));
    } catch (error) {
        failed(error);
        const retry = document.createElement("button");
        retry.textContent = t("retry");
        retry.onclick = () => location.reload();
        form.replaceWith(retry);
    }
});
