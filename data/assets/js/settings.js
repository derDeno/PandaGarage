"use strict";

function restarting(message, redirect = true) {
    document.querySelectorAll("main button,main input,main select").forEach(node => node.disabled = true);
    notice((message ? t(message) + " " : "") + t("title-restarting"));
    if (redirect) waitForBoot(8000, () => notice(t("request-failed"), true));
}

function waitForBoot(delay, onTimeout) {
    // The device may still be validating an update or acquiring an address.
    const deadline = Date.now() + 90000;
    async function check() {
        try {
            const info = await getData("info", 2500);
            if (info.version_fw) return location.replace("/");
        } catch { /* Offline during reset. */ }
        if (Date.now() < deadline) setTimeout(check, 1500);
        else onTimeout();
    }
    setTimeout(check, delay);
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
    const dialog = $("update-dialog"), close = $("update-close"), message = $("update-message");
    const uploadBar = $("upload-progress"), installBar = $("install-progress");
    const status = $("install-status");
    const github = $("github-update"), githubStatus = $("github-update-status"), githubInstall = $("github-install");
    let offer;

    function startDialog(fromGithub) {
        forms.forEach(form => [...form.elements].forEach(field => field.disabled = true));
        githubInstall.disabled = true;
        notice();
        close.hidden = true;
        $("upload-label").hidden = uploadBar.hidden = fromGithub;
        $("update-title").textContent = t(fromGithub ? "ota-github" : "ota-fw");
        uploadBar.value = installBar.value = 0;
        $("upload-percent").textContent = "0%";
        status.textContent = t(fromGithub ? "ota-writing" : "ota-waiting");
        message.className = "";
        message.textContent = t("text-ota-update");
        dialog.showModal();
    }

    async function githubState(result, pending, timeout) {
        const deadline = Date.now() + timeout;
        while (pending.includes(result.state) && Date.now() < deadline) {
            await new Promise(resolve => setTimeout(resolve, 750));
            result = await getData("ota/github");
        }
        return result;
    }

    async function checkGithub() {
        githubInstall.disabled = true;
        offer = undefined;
        try {
            const initial = await getData("ota/github");
            github.hidden = false;
            githubStatus.textContent = t("ota-github-checking");
            const result = await githubState(initial, ["idle", "checking", "awaiting_clock"], 40000);
            if ((result.state === "available" || result.state === "install_failed") && result.tag) {
                offer = result;
                githubStatus.textContent = result.tag;
                githubInstall.textContent = t(result.reinstall ? "ota-github-reinstall" : "btn-update");
                githubInstall.disabled = false;
            } else {
                githubStatus.textContent = t(result.state === "current" || result.state === "no_release" ||
                    result.state === "no_asset" ? "ota-github-unavailable" : "ota-github-check-failed");
            }
        } catch (error) {
            if (error.status !== 404) githubStatus.textContent = t("ota-github-check-failed");
        }
    }

    githubInstall.onclick = async () => {
        if (!offer || githubInstall.disabled || dialog.open) return;
        startDialog(true);
        installBar.removeAttribute("value");
        try {
            const initial = JSON.parse(await api("ota/github", offer.tag, "POST"));
            const result = await githubState(initial, ["installing"], 150000);
            if (result.state === "install_failed") return showError(t("title-ota-failed"));
            if (result.state !== "staged") return showError(t("ota-disconnected"));
            installed();
        } catch (error) {
            showError(t(error.status === 423 ? "reset-pending" :
                error.status ? "title-ota-failed" : "ota-disconnected"));
            void checkGithub();
        }
    };
    dialog.oncancel = event => { if (close.hidden) event.preventDefault(); };
    close.onclick = () => dialog.close();

    function sent(percent) {
        uploadBar.value = percent;
        $("upload-percent").textContent = percent + "%";
        if (!installBar.value) {
            installBar.removeAttribute("value");
            status.textContent = t(percent === 100 ? "ota-verifying" : "ota-writing");
        }
        if (percent === 100) message.textContent = t("ota-finishing");
    }

    function showError(text) {
        message.className = "error";
        message.textContent = text;
        close.hidden = false;
        close.focus();
        githubInstall.disabled = !offer;
        for (const form of forms) {
            form.elements.file.disabled = false;
            form.elements.file.onchange();
        }
    }

    function installed() {
        sent(100);
        installBar.value = 100;
        status.textContent = t("ota-done");
        let seconds = 5;
        const countdown = () => {
            message.textContent = t("title-ota-complete") + " " + t("title-restarting");
            if (seconds > 0) {
                message.textContent += " (" + seconds-- + " s)";
                setTimeout(countdown, 1000);
            } else {
                waitForBoot(0, () => showError(t("ota-unreachable")));
            }
        };
        countdown();
    }

    for (const form of forms) {
        const file = form.elements.file;
        const button = form.querySelector("button");
        file.onchange = () => {
            const selected = file.files[0];
            button.disabled = !selected?.size || selected.size > 0x370000 || !/\.bin$/i.test(selected.name);
            notice(button.disabled && selected ? t("invalid-file") : "", true);
        };
        form.onsubmit = async event => {
            event.preventDefault();
            if (button.disabled || dialog.open) return;
            const body = new FormData(form);
            startDialog(false);
            let events;
            try {
                // The stream is shared. Only this upload's HTTP response confirms success.
                if (window.EventSource) events = new EventSource("/api/events");
                events?.addEventListener("ota-progress", event => {
                    const percent = Number(event.data);
                    if (percent > installBar.value && percent < 100) {
                        installBar.value = percent;
                        status.textContent = percent + "%";
                    }
                });
                await api("ota/fw", body, "POST", 150000, sent);
                installed();
            } catch (error) {
                installBar.value = 0;
                status.textContent = t("ota-incomplete");
                showError(t(error.status === 423 ? "reset-pending" :
                    error.status ? "title-ota-failed" : "ota-disconnected"));
            } finally {
                events?.close();
            }
        };
    }
    void checkGithub();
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
