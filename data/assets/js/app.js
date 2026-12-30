"use strict";

const $ = id => document.getElementById(id);
let page;
const languages = {de:"Deutsch", en:"English", es:"Español", fr:"Français", it:"Italiano", nl:"Nederlands"};
const paths = {
    system:"M12 2a10 10 0 1 0 0 20 10 10 0 1 0 0-20M12 2a10 10 0 0 1 0 20Z",
    light:"M12 7a5 5 0 1 0 0 10 5 5 0 1 0 0-10M12 2v2m0 16v2M2 12h2m16 0h2M5 5l1.5 1.5m11 11L19 19M5 19l1.5-1.5m11-11L19 5",
    dark:"M21 13A9 9 0 0 1 11 3a9 9 0 1 0 10 10Z",
    dashboard:"M3 10 12 3l9 7v11H3z M7 21V11h10v10 M7 14h10 M7 17h10",
    info:"M21 12a9 9 0 1 1-18 0 9 9 0 0 1 18 0M12 16v-5h-1M12 7.5v.1",
    logs:"M6 3h12a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2M8 8h8M8 12h8M8 16h4",
    settings:"m9 4 1-2h4l1 2 2 1 2 .1 2 3.5-1 2v3l1 2-2 3.5-2-.1-2 1-1 2h-4l-1-2-2-1-2 .1-2-3.5 1-2v-3l-1-2L5 5l2 .1z M15.5 12a3.5 3.5 0 1 1-7 0 3.5 3.5 0 0 1 7 0",
    globe:"M21.5 12a9.5 9.5 0 1 1-19 0 9.5 9.5 0 0 1 19 0M2.5 12h19M12 2.5q-8 9.5 0 19 8-9.5 0-19",
    up:"m5 11 7-7 7 7M12 4v16", down:"m5 13 7 7 7-7M12 20V4",
    stop:"M7 5h10q2 0 2 2v10q0 2-2 2H7q-2 0-2-2V7q0-2 2-2",
    half:"M3 20V4h18v16M3 8h18M3 12h18M3 20h18",
    vent:"M3 8h10a3 3 0 1 0-3-3M2 12h17a2.5 2.5 0 1 0-2.5-2.5M4 16h9a3 3 0 1 1-3 3",
    bulb:"M9 17c0-3-4-4-4-8a7 7 0 0 1 14 0c0 4-4 5-4 8zM10 21h4",
    temperature:"M9 13V5a3 3 0 0 1 6 0v8a5 5 0 1 1-6 0M12 10v7m0 0v.5",
    humidity:"M12 2C10 6 5 10 5 14a7 7 0 1 0 14 0c0-4-5-8-7-12zM9 14q0 2 2 3",
    pressure:"M4 19a10 10 0 1 1 16 0zM12 14l5-6M6 13H5m7-7V5m7 8h-1",
    lux:"M17 12a5 5 0 1 1-10 0 5 5 0 0 1 10 0M12 2v2m0 16v2M2 12h2m16 0h2M5 5l1 1m12 12 1 1M5 19l1-1M18 6l1-1",
    device:"M5 5h14v14H5zM9 9h6v6H9zM9 2v3m6-3v3M9 19v3m6-3v3M2 9h3m-3 6h3m14-6h3m-3 6h3",
    wifi:"M2 8q10-9 20 0M5 12q7-6 14 0M8 16q4-3 8 0M12 20v-.2",
    security:"M12 2 3 6q0 12 9 16 9-4 9-16zM8 12l3 3 5-6",
    ha:"M3 10 12 3l9 7v11H3zM12 21v-9m0 5-4-4m4 4 4-4",
    backup:"M4 3h12l4 4v14H4z M8 3v6h8V3M8 21v-8h8v8",
    update:"M12 3v12m-5-5 5 5 5-5M4 15v5h16v-5",
    restart:"M4 10a8.5 8.5 0 1 1 1 7M4 4v6h6",
    logout:"M10 3H4v18h6M9 12h12l-5-5m5 5-5 5",
    eye:"M2 12q10-15 20 0-10 15-20 0M15 12a3 3 0 1 1-6 0 3 3 0 0 1 6 0",
    right:"m9 6 6 6-6 6", back:"m15 6-6 6 6 6"
};

function icon(name) {
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    svg.setAttribute("viewBox", "0 0 24 24");
    svg.setAttribute("class", "icon " + name);
    svg.setAttribute("aria-hidden", "true");
    const path = document.createElementNS(svg.namespaceURI, "path");
    path.setAttribute("d", paths[name]);
    svg.append(path);
    return svg;
}

const storage = {
    get(key) { try { return localStorage.getItem(key); } catch { return null; } },
    set(key, value) { try { localStorage.setItem(key, value); } catch {} },
    clearAuth() { try { localStorage.removeItem("token"); localStorage.removeItem("lastAuthCheck"); } catch {} }
};

// Apply the saved appearance before the first paint, even on a slow connection.
const systemDark = matchMedia("(prefers-color-scheme: dark)");
function setTheme(value) {
    const mode = value === "light" || value === "dark" ? value : "system";
    document.documentElement.dataset.theme = mode === "system" ? (systemDark.matches ? "dark" : "light") : mode;
    if ($("theme")) {
        $("theme").value = mode;
        $("theme-icon").replaceChildren(icon(mode));
    }
}
setTheme(storage.get("theme"));
systemDark.addEventListener("change", () => setTheme($("theme")?.value || storage.get("theme")));
window.addEventListener("storage", event => {
    if (event.key === "theme" || event.key === null) setTheme(storage.get("theme"));
});

let strings = {};
let catalog;
const t = key => catalog ? catalog.translate(key) : strings[key] ?? key;
function translate() {
    document.querySelectorAll("[i18n]").forEach(node => node.textContent = t(node.getAttribute("i18n")));
    document.querySelectorAll("[data-label]").forEach(node => node.setAttribute("aria-label", t(node.dataset.label)));
    $("theme").title = t("theme");
    const title = document.querySelector("h1");
    if (title) document.title = title.textContent + " – PandaGarage";
}

function checkResponse(url, status, pending) {
    if ((status === 423 || pending === "1") && !$("reset-warning")) {
        const warning = document.createElement("aside");
        warning.id = "reset-warning";
        warning.setAttribute("role", "alert");
        warning.setAttribute("i18n", "reset-pending");
        warning.textContent = t("reset-pending");
        document.querySelector("main")?.prepend(warning);
    }
    if (status < 200 || status >= 300) throw Object.assign(Error(url), {status});
}

async function request(url, options = {}, timeout = 7000) {
    const abort = new AbortController();
    const timer = setTimeout(() => abort.abort(), timeout);
    try {
        const response = await fetch(url, {...options, signal:abort.signal});
        checkResponse(url, response.status, response.headers.get("X-Reset-Pending"));
        return await response.text();
    } finally {
        clearTimeout(timer);
    }
}

// XHR reports bytes sent by the browser. Keep the multipart boundary browser-generated.
async function upload(url, body, headers, timeout, progress) {
    const xhr = new XMLHttpRequest();
    xhr.open("POST", url);
    for (const [name, value] of Object.entries(headers)) xhr.setRequestHeader(name, value);
    xhr.timeout = timeout;
    xhr.upload.onprogress = event => {
        if (event.lengthComputable && event.total) progress(Math.floor(100 * event.loaded / event.total));
    };
    xhr.upload.onload = () => progress(100);
    await new Promise((resolve, reject) => {
        xhr.onload = resolve;
        xhr.onerror = xhr.onabort = xhr.ontimeout = () => reject(Error(url));
        xhr.send(body);
    });
    try { checkResponse(url, xhr.status, xhr.getResponseHeader("X-Reset-Pending")); }
    catch (error) {
        try { error.reason = JSON.parse(xhr.responseText).error; } catch {}
        throw error;
    }
    return xhr.responseText;
}

function loginRequired() {
    storage.clearAuth();
    location.replace("/auth?r=" + encodeURIComponent(location.pathname + location.hash));
}
async function api(path, body, method = body === undefined ? "GET" : "POST", timeout, onUpload) {
    const headers = {};
    const token = storage.get("token");
    if (token && page !== "auth" && page !== "captive") headers.Authorization = token;
    if (path === "control") headers["X-Access-Source"] = "webui";
    if (body && typeof body !== "string" && !(body instanceof FormData)) body = new URLSearchParams(body);
    try {
        if (onUpload) return await upload("/api/" + path, body, headers, timeout, onUpload);
        return await request("/api/" + path, {method, headers, body, cache:"no-store"}, timeout);
    } catch (error) {
        if (error.status === 403 && page !== "auth") loginRequired();
        throw error;
    }
}
async function getData(path, timeout) {
    return JSON.parse(await api(path, undefined, "GET", timeout));
}

let language;
async function setupLanguage() {
    const select = $("language");
    const saved = storage.get("lang");
    const loaded = new Map();
    const load = async code => {
        const dict = JSON.parse(await request("/assets/js/i18n/" + code + ".json"));
        loaded.set(code, dict);
        return dict;
    };
    function apply(code) {
        language = code;
        strings = loaded.get(code) || {};
        $("locale").textContent = code.toUpperCase();
        translate();
    }
    function changed(code) {
        apply(code);
        storage.set("lang", code);
        if (page === "info" || page === "logs") location.reload();
        else document.dispatchEvent(new Event("translated"));
    }
    if (window.createPandaCoreI18n) {
        // Preserve the language set by older firmware, device settings and restore.
        if (Object.hasOwn(languages, saved)) storage.set("pandacore.language", saved);
        catalog = createPandaCoreI18n(select, load);
        await catalog.ready;
        if (!loaded.has(select.value)) throw Error("No language catalog");
        apply(select.value);
        // PandaCore sets lang after the new catalog has loaded.
        new MutationObserver(() => changed(select.value))
            .observe(document.documentElement, {attributes:true, attributeFilter:["lang"]});
        return;
    }
    // Legacy standalone pages can run without the ESP-IDF component.
    async function choose(code) {
        await load(code);
        select.value = document.documentElement.lang = code;
    }
    const code = saved || navigator.language.split("-")[0];
    await choose(Object.hasOwn(languages, code) ? code : "en").catch(() => choose("en"));
    apply(select.value);
    select.onchange = async () => {
        select.disabled = true;
        try { await choose(select.value); changed(select.value); }
        catch (error) { select.value = language; failed(error); }
        finally { select.disabled = false; }
    };
}

function githubStatus(force = false) {
    return getData(force ? "ota/github?refresh=1" : "ota/github");
}

async function revoke(token) {
    if (token?.startsWith("Bearer ")) {
        await request("/api/logout", {method:"POST", headers:{Authorization:token}}, 4000);
    }
}

function notice(message = "", error = false) {
    const box = $("notice");
    box.hidden = !message;
    box.classList.toggle("error", error);
    box.textContent = message;
}
function failed(error) {
    if (error.status === 423) return notice(t("reset-pending"), true);
    notice(t(error.status === 503 ? "busy" : "request-failed"), true);
}
function confirmAction(label, question = label + "?", warning = "") {
    const dialog = document.createElement("dialog");
    dialog.className = "panel";
    dialog.setAttribute("aria-labelledby", "confirm-title");
    dialog.innerHTML = `<form method="dialog" class="stack">
        <h2 id="confirm-title" tabindex="-1" autofocus></h2>
        <p id="confirm-warning"></p>
        <div class="actions">
            <button value="cancel"></button>
            <button value="confirm" class="danger"></button>
        </div>
    </form>`;
    dialog.querySelector("h2").textContent = question;
    const message = dialog.querySelector("p");
    message.hidden = !warning;
    message.textContent = warning;
    if (warning) dialog.setAttribute("aria-describedby", message.id);
    dialog.querySelector("[value=cancel]").textContent = t("btn-cancel");
    dialog.querySelector("[value=confirm]").textContent = label;
    document.body.append(dialog);
    return new Promise(resolve => {
        dialog.onclose = () => {
            dialog.remove();
            resolve(dialog.returnValue === "confirm");
        };
        dialog.showModal();
    });
}
async function action(button, handler) {
    if (button.disabled) return;
    button.disabled = true;
    notice();
    try { await handler(); }
    catch (error) { failed(error); }
    finally { button.disabled = false; }
}

function header() {
    const bar = document.createElement("header");
    bar.innerHTML = `<div class="wrap">
        <a class="brand" href="/"><img src="/assets/img/icon.svg" width="36" height="33" alt="">PandaGarage</a>
        <div class="preferences">
            <label class="theme">
                <span id="theme-icon"></span>
                <select id="theme" data-label="theme">
                    <option value="system" i18n="theme-system"></option>
                    <option value="light" i18n="theme-light"></option>
                    <option value="dark" i18n="theme-dark"></option>
                </select>
            </label>
            <label class="locale" data-icon="globe"><span id="locale"></span><select id="language" data-label="input-device-language"></select></label>
        </div>
    </div>`;
    document.body.prepend(bar);
    setTheme(storage.get("theme"));
    $("theme").onchange = event => {
        setTheme(event.target.value);
        storage.set("theme", event.target.value);
    };
    if (!["auth", "captive", "404"].includes(page)) {
        const nav = document.createElement("nav");
        for (const name of ["dashboard", "info", "logs", "settings"]) {
            const link = document.createElement("a");
            link.href = name === "dashboard" ? "/" : "/" + name;
            const label = document.createElement("span");
            label.setAttribute("i18n", "nav-" + name);
            link.append(icon(name), label);
            if (name === page || (name === "settings" && location.pathname.startsWith("/settings"))) {
                link.setAttribute("aria-current", "page");
            }
            nav.append(link);
        }
        bar.querySelector(".preferences").before(nav);
    }
    for (const select of document.querySelectorAll("#language,select[name=lang]")) {
        for (const [code, label] of Object.entries(languages)) select.add(new Option(label, code));
    }
    document.querySelectorAll("[data-icon]").forEach(node => node.prepend(icon(node.dataset.icon)));
    document.querySelectorAll("input[type=password]").forEach(input => {
        const button = document.createElement("button");
        button.type = "button";
        button.className = "reveal";
        button.dataset.label = "pwd-visibility";
        button.setAttribute("aria-pressed", "false");
        button.append(icon("eye"));
        button.onclick = () => {
            const reveal = input.type === "password";
            input.type = reveal ? "text" : "password";
            button.setAttribute("aria-pressed", reveal);
        };
        input.after(button);
    });
    const msg = document.createElement("div");
    msg.id = "notice";
    msg.hidden = true;
    msg.setAttribute("role", "status");
    document.body.append(msg);
    msg.onclick = () => notice();
}

async function start() {
    page = location.pathname === "/captive/restore" ? "captive" : document.body.dataset.page;
    header();
    const translation = setupLanguage();
    // Require one new sign-in after migrating a persistent browser credential.
    if (window.createPandaCoreI18n && /^[a-f0-9]{64}$/i.test(storage.get("token"))) storage.clearAuth();
    const publicPage = ["auth", "captive", "404"].includes(page);
    const verify = !publicPage;
    try {
        await Promise.all([translation, verify && api("auth", null)]);
        document.body.classList.remove("loading");
        if (page === "auth") {
            $("reason").hidden = !location.search;
            $("login").onsubmit = event => {
                event.preventDefault();
                action($("btn-login"), async () => {
                    let result;
                    try { result = JSON.parse(await api("auth", {pwd:$("auth_login").value, session:"1"})); }
                    catch (error) {
                        if (error.status === 429) return notice(t("session-limit"), true);
                        if (error.status !== 401) throw error;
                        $("auth_login").value = "";
                        $("reason").hidden = true;
                        notice(t("alert-wrong-pwd"), true);
                        return;
                    }
                    storage.set("token", result.token);
                    if (storage.get("token") !== result.token) return notice(t("storage-error"), true);
                    const target = new URL(new URLSearchParams(location.search).get("r") || "/", location.origin);
                    location.replace(target.origin === location.origin ? target.href : "/");
                });
            };
        }
        return true;
    } catch (error) {
        if (error.status === 403) return false;
        document.body.classList.remove("loading");
        document.querySelector("main").replaceChildren();
        const retry = document.createElement("button");
        retry.textContent = strings.retry || "Retry";
        retry.onclick = () => location.reload();
        document.querySelector("main").append(strings["request-failed"] || "Connection failed", " ", retry);
        return false;
    }
}

const ready = new Promise(resolve => {
    document.addEventListener("DOMContentLoaded", () => resolve(start()), {once:true});
});
