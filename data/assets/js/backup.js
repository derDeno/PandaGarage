"use strict";

ready.then(ok => {
    if (!ok) return;
    const fresh = page === "captive";
    const choices = [...$("groups").querySelectorAll("input")];
    let file, preview, running = false;
    if (fresh) {
        $("export").hidden = $("login-field").hidden = $("groups").hidden = true;
        $("back").href = "/captive";
        $("back").querySelector("span").setAttribute("i18n", "title-welcome");
        translate();
    }

    function processFile(operation, value, password) {
        return new Promise((resolve, reject) => {
            const worker = new Worker("/assets/js/backup-worker.js");
            function end(result) {
                worker.terminate();
                if (result) resolve(result);
                else reject({status:400});
            }
            worker.onmessage = event => end(event.data);
            worker.onerror = () => end(null);
            worker.postMessage({operation, value, password});
        });
    }

    async function send(action, body, token) {
        const headers = {"Content-Type":"application/json"};
        if (token) headers.Authorization = token;
        try {
            return JSON.parse(await request("/api/backup/" + action, {
                method:"POST", headers, body:JSON.stringify(body), cache:"no-store"
            }, 15000));
        } finally {
            if (token !== storage.get("token")) await revoke(token).catch(() => {});
        }
    }
    async function login() {
        if (fresh) return;
        const result = JSON.parse(await api("auth", {pwd:$("admin").value, session:"temporary"}));
        if (!result.token) throw {status:401};
        return result.token;
    }

    async function run(work) {
        if (running || (!fresh && !$("admin").reportValidity())) return;
        notice();
        running = true;
        $("tools").inert = true;
        $("working").hidden = false;
        try {
            await work();
        } catch (error) {
            const key = {400:"backup-invalid", 401:"alert-wrong-pwd", 403:"alert-wrong-pwd",
                409:"backup-busy", 413:"backup-invalid", 429:"session-limit"}[error.status];
            if (key) notice(t(key), true);
            else failed(error);
        } finally {
            running = false;
            $("tools").inert = false;
            $("working").hidden = true;
        }
    }

    function protect() {
        const plain = !$("encrypt").checked;
        $("protection").hidden = $("password").disabled = $("repeat").disabled = plain;
        $("plaintext").hidden = !plain;
        if (plain) $("password").value = $("repeat").value = "";
    }
    $("encrypt").onchange = protect;
    protect();

    $("export").onsubmit = async event => {
        event.preventDefault();
        if (fresh || running) return;
        const password = $("encrypt").checked ? $("password").value : null;
        if (password !== null && (password.length < 8 || password !== $("repeat").value))
            return notice(t("backup-mismatch"), true);
        if (password === null && !await confirmAction(t("backup-download"), t("backup-plain"))) return;
        await run(async () => {
            const data = await send("export", {}, await login());
            data.created = new Date().toISOString();
            const file = await processFile("pack", data, password);
            const name = data.settings.device.name.replace(/[^\p{L}\p{N}._-]/gu, "_");
            const link = document.createElement("a");
            link.href = URL.createObjectURL(new Blob([JSON.stringify(file, null, 2)], {type:"application/json"}));
            link.download = "PandaGarage-Backup-" + name + "-" + data.created.slice(0, 10) + ".json";
            link.click();
            setTimeout(() => URL.revokeObjectURL(link.href), 60000);
            $("password").value = $("repeat").value = $("admin").value = "";
            $("encrypt").checked = true;
            protect();
        });
    };

    function resetPreview() {
        preview = null;
        $("preview").hidden = true;
        $("review").hidden = false;
        for (const box of choices) box.checked = true;
        $("apply").disabled = false;
    }
    $("tools").addEventListener("input", () => notice());
    $("unlock").oninput = resetPreview;
    $("file").onchange = async () => {
        notice();
        resetPreview();
        file = null;
        $("review").disabled = true;
        $("unlock").value = "";
        $("unlock-field").hidden = true;
        $("unlock").required = false;
        const input = $("file").files[0];
        if (!input) return;
        try {
            if (input.size > 16384) throw Error();
            const parsed = JSON.parse(new TextDecoder("utf-8", {fatal:true}).decode(await input.arrayBuffer()));
            if (input !== $("file").files[0]) return;
            if (parsed.format !== "PandaGarage" || !["none","PBKDF2-SHA256-600000/AES-256-GCM"].includes(parsed.protection))
                throw Error();
            file = parsed;
            $("unlock-field").hidden = file.protection === "none";
            $("unlock").required = !$("unlock-field").hidden;
            $("review").disabled = false;
        } catch { notice(t("backup-invalid"), true); }
    };

    $("import").onsubmit = event => {
        event.preventDefault();
        if (!file || preview) return;
        run(async () => {
            const data = await processFile("unpack", file, $("unlock").value);
            if (!Number.isFinite(Date.parse(data.created)) || new Date(data.created).toISOString() !== data.created)
                throw {status:400};
            const token = await login();
            const result = await send("preview", {data}, token);
            if (result.status !== "valid") throw {status:400};
            $("device-name").textContent = data.settings.device.name;
            $("created").textContent = new Date(data.created).toLocaleString(language);
            $("firmware").textContent = data.firmware;
            $("hardware").textContent = data.hardware;
            $("unlock").value = "";
            $("unlock-field").hidden = $("review").hidden = true;
            $("unlock").required = false;
            preview = data;
            $("preview").hidden = false;
            $("preview").scrollIntoView({block:"nearest"});
        });
    };
    $("groups").onchange = () => { $("apply").disabled = !choices.some(box => box.checked); };
    $("apply").onclick = async () => {
        if (!preview || running || !await confirmAction(t("backup-restore"), t("backup-confirm"), t("backup-restart"))) return;
        await run(async () => {
            const groups = choices.filter(box => fresh || box.checked).map(box => box.value);
            const result = await send("restore", {data:preview, groups}, await login());
            if (!["trial","saved"].includes(result.status)) throw Error();
            if (groups.includes("security")) storage.clearAuth();
            if (groups.includes("device")) storage.set("lang", preview.settings.device.lang);
            file = preview = null;
            $("admin").value = $("file").value = "";
            const message = document.createElement("p");
            message.className = "panel";
            message.setAttribute("i18n", result.status === "trial" ? "backup-trial" : "backup-done");
            $("tools").replaceChildren(message);
            translate();
            window.scrollTo(0, 0);
        });
    };
});
