// Run with Node and Playwright installed. No requests reach the physical device.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const http = require("node:http");
const { chromium } = require("playwright");

const root = path.resolve(process.env.PG_WEBROOT || path.join(__dirname, "../data"));
const door = {state:"closed", statusFresh:true, position_current:0, light:false};
const sensor = {temperature:21.7, humidity:56, pressure:1013, lux:234};
const device = {name:"Garage", lang:"de", sensorUpdateInterval:10000, tempUnit:0, thresholdTemp:0.5,
    thresholdLight:10, thresholdHumidity:1, thresholdPressure:1, externalSensorSet:true, externalSensor:1,
    hcpProfile:"legacy", hcpAddress:2, hcpExpert:false, hcpPause:true, logLevel:2, logAccess:true,
    buzzerSet:true, buzzerTune:1};
const fixtures = {
    auth:{token:"fixture"}, status:{door, sensor},
    info:{name:"PandaGarage", hostname:"garage-wifi", mdnsHostname:"garage-2.local",
        rssi:-65, ip:"192.168.1.30", mac:"12:34:56:78:9A:BC",
        uptime:1234567, time:1797378900, restartReason:"Power on", version_fw:"2.0.0",
        target:"esp32s3", idfVersion:"v6.1", bootId:0, freeHeap:10000, minimumFreeHeap:8000,
        version_hw:"2", sn:"PG12345678"},
    hcp:{state:"ok", ready:true, statusFresh:true, profile:"legacy", address:2, driveModel:"SupraMatic",
        driveSerial:"1234567B6", driveFirmware:"1.2", driveArticleNumber:"123456", driveRevision:"2",
        identity:{phase:"done", rejected:0, events:[{ms:3010,kind:"serial",result:"request"}]},
        driveStatistics:{supported:true, canRead:true, doorCycles:2147, operatingHours:310, ageMs:12300},
        driveClock:{supported:true, driveTime:"2026-12-16T08:13:52", canRead:true},
        faultHistory:{supported:true, canRead:true, entries:[{code:3,detail:4,slot:2}], ageMs:2000}},
    "settings/device":device, "settings/ha":{activate:true, ip:"127.0.0.1", port:1883, user:"mqtt", pwd:"test"},
    "settings/security":{useAuth:true}, "log/debug":'2026-12-16 00:01;2;BOOT;"hello; <b>test</b>"',
    "log/access":"[2026-12-16] - [webui] - Door opened", diagnose:{status:"ok"},
    "setup/1":{allowRestore:true,name:"PandaGarage"}, "setup/3":{ip:"192.168.1.30",pwd:"example"}
};
const snapshot = fixtures["backup/export"] = {schema:1, hardware:"HW-2", firmware:"2.0.0", settings:{
    device:{name:"Garage",lang:"de"}, wifi:{ssid:"Gäste",pwd:"wifi-fixture"},
    ha:fixtures["settings/ha"], sensors:{thresholdTemp:0.5}, drive:{hcpPause:true},
    security:{adminPwd:"a".repeat(64),useAuth:true}
}};
fixtures["backup/preview"] = {status:"valid"};
fixtures["backup/restore"] = {status:"trial"};
let stream, last, failure, holdUpload, githubState, githubPost, logoutToken, loginMode;
let refreshes = 0;
const backupRequests = [];
const send = (res, type, data) => res.write("event: " + type + "\ndata: " + JSON.stringify(data) + "\n\n");
const server = http.createServer(async (req, res) => {
    const url = new URL(req.url, "http://localhost").pathname;
    if (!url.startsWith("/api/")) {
        const name = url === "/captive/restore" ? "/settings/backup.html" : url === "/" || url === "/settings" ? url + "/index.html" : url.includes(".") ? url : url + ".html";
        if (["/shared/i18n.js","/shared/release-notes.js","/shared/ota.js","/shared/ota.css"].includes(name) && !fs.existsSync(path.join(root, name + ".gz"))) {
            const web = process.env.PG_CORE_WEB || path.resolve(__dirname, "../managed_components/derdeno__pandacore/web");
            const script = path.join(web, name);
            if (!fs.existsSync(script)) return res.writeHead(404).end();
            res.setHeader("Content-Type", name.endsWith(".css") ? "text/css" : "text/javascript;charset=utf-8");
            return res.end(fs.readFileSync(script));
        }
        const file = path.join(root, name);
        if (!file.startsWith(root + path.sep)) return res.writeHead(404).end();
        const types = {js:"text/javascript", css:"text/css", html:"text/html", svg:"image/svg+xml", json:"application/json"};
        res.setHeader("Content-Type", types[file.split(".").pop()] + ";charset=utf-8");
        if (fs.existsSync(file)) return res.end(fs.readFileSync(file));
        if (!fs.existsSync(file + ".gz")) return res.writeHead(404).end();
        res.setHeader("Content-Encoding","gzip");
        return res.end(fs.readFileSync(file + ".gz"));
    }
    const key = url.slice(5);
    if (failure === key) return res.writeHead(key === "auth" ? 403 : 503).end();
    if (key === "ota/github") {
        if (req.url.endsWith("?refresh=1")) refreshes++;
        if (!githubState) return res.writeHead(404).end();
        if (req.method === "POST") {
            let tag = "";
            for await (const chunk of req) tag += chunk;
            githubPost = {tag, authorization:req.headers.authorization};
            githubState = {state:"installing"};
        }
        return res.end(JSON.stringify(githubState));
    }
    if (["events","network-test","network-scan"].includes(key)) {
        res.writeHead(200, {"Content-Type":"text/event-stream"});
        if (key === "events") {
            stream = res;
            send(res, "door", {door});
        } else if (key === "network-test") send(res, "network-test-result", {status:"connected"});
        else {
            send(res, "network-found", {ssid:"WLAN <b>1</b>", rssi:-54});
            send(res, "scan-finished", 1);
        }
        return;
    }
    if (req.method !== "GET") {
        let body = "";
        for await (const chunk of req) body += chunk;
        if (key.startsWith("backup/")) backupRequests.push({key, body:JSON.parse(body), headers:req.headers});
        last = {key, body:new URLSearchParams(body), headers:req.headers};
        if (key === "logout") logoutToken = req.headers.authorization;
        if (key === "auth" && last.body.has("pwd")) {
            loginMode = last.body.get("session");
            if (failure === "session-limit") return res.writeHead(429).end();
        }
        if (key.startsWith("ota/") && holdUpload) return holdUpload(res, body);
    }
    const data = fixtures[key] ?? {status:"ok"};
    res.end(typeof data === "string" ? data : JSON.stringify(data));
});

async function test() {
    await new Promise(resolve => server.listen(0, "127.0.0.1", resolve));
    const browser = await chromium.launch();
    try {
        const page = await browser.newPage({locale:"de-DE", baseURL:"http://127.0.0.1:" + server.address().port});
        page.setDefaultTimeout(4000);
        const errors = [];
        page.on("pageerror", error => { errors.push(error.message); console.error(error); });
        page.on("dialog", dialog => {
            errors.push("Unexpected browser dialog: " + dialog.message());
            return dialog.dismiss();
        });
        await page.route("https://**", route => route.abort());
        async function open(url) {
            await page.goto(url);
            await page.waitForSelector("body:not(.loading)");
            await page.locator(".busy").first().waitFor({state:"detached"});
        }
        async function shot(name) {
            if (!process.env.PG_SHOTS) return;
            await page.evaluate(() => Promise.allSettled(document.getAnimations()
                .filter(animation => animation instanceof CSSTransition)
                .map(animation => animation.finished)));
            await page.screenshot({path:path.join(process.env.PG_SHOTS, name + ".png"),fullPage:true});
        }
        page.on("request", r => { if (r.url().startsWith("https://api.github.com/")) errors.push("Browser GitHub request"); });
        fixtures.status.version_fw = "2.2.0";
        for (const result of [{state:"no_asset"}, {state:"available", tag:"2.2.0", reinstall:true}]) {
            githubState = result;
            const checked = page.waitForResponse(r => r.url().endsWith("/api/ota/github"));
            await open("/");
            await checked;
            assert(await page.locator("#alert-update").isHidden());
        }
        githubState = {state:"available", tag:"2.2.1", reinstall:false};
        await open("/");
        await page.click('#alert-update [i18n="alert-fw-update-text"]');
        await page.waitForURL("/settings/update");
        await page.waitForSelector("#github-install:enabled");
        assert.equal(await page.textContent("#firmware-latest"), githubState.tag);
        githubState = undefined;
        delete fixtures.status.version_fw;

        // Hold the response until the placeholder has actually been painted.
        const request = new Promise(resolve => page.route("**/api/settings/device", resolve, {times:1}));
        await page.goto("/settings/device");
        const pending = await request;
        const panel = page.locator("#settings > .panel").first();
        await page.waitForFunction(() => getComputedStyle(document.querySelector("#settings")).opacity === "1");
        const height = await panel.evaluate(el => {
            window.fades = [];
            el.addEventListener("transitionrun", event => {
                if (event.propertyName === "opacity") window.fades.push(event.pseudoElement || "content");
            });
            return el.offsetHeight;
        });
        await pending.continue();
        await page.waitForFunction(() => window.fades.includes("::before") && window.fades.includes("content"));
        assert.equal(await panel.evaluate(el => el.offsetHeight), height);
        await page.emulateMedia({reducedMotion:"reduce"});
        assert.equal(await panel.evaluate(el => getComputedStyle(el,"::before").transitionDuration), "0s");
        await page.emulateMedia({reducedMotion:"no-preference"});
        await open("/");
        await page.waitForSelector("#btn-door-up:enabled");
        const scheme = () => page.evaluate(() => getComputedStyle(document.documentElement).colorScheme);
        assert.equal(await page.inputValue("#theme"), "system");
        await page.emulateMedia({colorScheme:"dark"});
        await page.waitForSelector('html[data-theme="dark"]');
        assert.equal(await scheme(), "dark");
        await shot("desktop-dark");
        await page.selectOption("#theme", "light");
        assert.equal(await scheme(), "light");
        await shot("desktop");
        await page.setViewportSize({width:390,height:844});
        await shot("mobile");
        await page.selectOption("#theme", "dark");
        await page.emulateMedia({colorScheme:"light"});
        await shot("mobile-dark");
        await open("/");
        await page.waitForSelector("#btn-door-up:enabled");
        assert.equal(await page.inputValue("#theme"), "dark");
        assert.equal(await scheme(), "dark");
        await page.selectOption("#theme", "system");
        assert.equal(await scheme(), "light");
        assert.ok(await page.evaluate(() => document.getElementById("sensor-row").getBoundingClientRect().bottom <=
            document.querySelector("nav").getBoundingClientRect().top));
        for (const action of ["open","close","half","vent","stop","light"]) {
            const response = page.waitForResponse(r => r.url().endsWith("/api/control"));
            await page.click(action === "light" ? "#switch-light" : "[data-action=" + action + "]");
            await response;
            assert.equal(last.body.get("action"), action);
            assert.equal(last.headers["x-access-source"], "webui");
        }
        send(stream,"door",{door:{...door, state:"opening h", position_current:45, light:true, actuatorHint:true}});
        await page.waitForSelector("#drive-hint:visible");
        assert.equal(await page.textContent("#door-position-val"),"45 %");
        assert.equal(await page.isChecked("#switch-light"),true);
        await page.waitForFunction(() => {
            const panels = document.getElementById("door-panels");
            const matrix = new DOMMatrix(getComputedStyle(panels).transform);
            return Math.abs(matrix.m42 + 63) < 0.1;
        });
        await shot("opening");
        send(stream,"door",{sensor:{temperature:"22.50",externalSensor:5,extSensorData:'{"range":125,"lux":32}'}});
        send(stream,"door",{sensor:{humidity:50}});
        await page.waitForSelector("#ext-range");
        assert.equal(await page.locator("#external .metric").count(),2);
        send(stream,"door",{door:{...door, commandReady:false, position_current:37}});
        await page.waitForSelector("#btn-door-up:disabled");
        assert.equal(await page.textContent("#door-position-val"),"37 %");
        assert.equal(await page.isDisabled("#switch-light"),true);
        assert.equal(await page.isDisabled("#btn-door-stop"),true);
        send(stream,"door",{door:{...door, state:"opening", commandReady:false, stopReady:true}});
        await page.waitForSelector("#btn-door-stop:enabled");
        assert.equal(await page.textContent("#connection"),"Keine Antwort gesendet");
        assert.equal(await page.isDisabled("#btn-door-up"),true);
        assert.equal(await page.isDisabled("#btn-door-down"),true);
        assert.equal(await page.isDisabled("#switch-light"),true);
        const stopped = page.waitForResponse(r => r.url().endsWith("/api/control"));
        await page.click("#btn-door-stop");
        await stopped;
        assert.equal(last.body.get("action"), "stop");
        send(stream,"door",{door:{...door, commandReady:false, stopReady:false, latePoll:true}});
        await page.locator("#connection").filter({hasText:"Abfragen zu spät"}).waitFor();
        assert.equal(await page.isDisabled("#btn-door-stop"),true);
        send(stream,"door",{door:{statusFresh:false,state:"not connected"}});
        await page.waitForSelector("#btn-door-stop:disabled");
        await page.waitForSelector("#btn-door-up:disabled");
        assert.equal(await page.isHidden("#drive-hint"),true);
        send(stream,"door",{door});
        await page.waitForSelector("#btn-door-up:enabled");
        failure = "control";
        await page.click("#btn-door-up");
        await page.waitForSelector("#notice.error");
        assert.equal(await page.isEnabled("#btn-door-up"), true);
        failure = "status";
        stream.end();
        await page.waitForSelector("#btn-door-up:disabled");
        failure = null;
        await page.waitForSelector("#btn-door-up:enabled", {timeout:6000});
        await page.selectOption("#language","fr");
        await page.waitForSelector("html[lang=fr]");
        await page.selectOption("#language","de");
        await page.waitForSelector("html[lang=de]");
        await open("/info#hcp-faults");
        assert.equal(await page.locator('[i18n="text-changelog"]').getAttribute("href"),
            "https://derdeno.github.io/PandaGarage/changelog/");
        for (const text of ["esp32s3", "v6.1", "8000 B", "0"])
            assert.ok((await page.locator("#info dd").allTextContents()).includes(text));
        const hostname = page.locator("#info dl > div").filter({hasText:/^Hostname/}).locator("dd");
        assert.equal(await hostname.textContent(), "garage-2.local");
        assert.equal(await page.locator("#info dd").first().textContent(), "PandaGarage");
        await page.waitForSelector("#hcp-faults[open]");
        if (process.env.PG_SHOTS) {
            const viewport = page.viewportSize();
            await page.setViewportSize({...viewport, height:await page.evaluate(() => document.documentElement.scrollHeight)});
            await shot("info");
            await page.setViewportSize(viewport);
        }
        await page.check("#hcp-expert-mode");
        await page.waitForSelector("#hcp-read-statistics:visible");
        assert.ok(await page.locator("tr").filter({hasText:"3010SN"}).count());
        fixtures.hcp.state = "no_reply";
        fixtures.hcp.ready = false;
        delete fixtures.info.mdnsHostname;
        await open("/info");
        assert.equal(await hostname.textContent(), "garage-wifi");
        fixtures.info.mdnsHostname = "garage-2.local";
        await page.locator("#hcp-diagnostics [role=status]").filter({hasText:"Keine Antwort gesendet"}).waitFor();
        fixtures.hcp.state = "late_poll";
        await open("/info");
        await page.locator("#hcp-diagnostics [role=status]").filter({hasText:"Abfragen zu spät"}).waitFor();
        fixtures.hcp.state = "ok";
        fixtures.hcp.ready = true;
        await open("/logs");
        assert.deepEqual(await page.locator("section").evaluateAll(nodes => nodes.map(n => n.id)), ["debug", "access"]);
        assert.match(await page.textContent("#debug"), /<b>test<\/b>/);
        await page.click("#debug button");
        await page.click("dialog [value=cancel]");
        assert.equal(await page.isEnabled("#debug button"), true);
        await page.click("#debug button");
        await page.click("dialog [value=confirm]");
        await page.waitForSelector("#debug .actions[hidden]", {state:"attached"});
        await page.route("**/api/log/debug", route => route.fulfill({status:200, body:""}));
        await page.route("**/api/log/access", route => route.fulfill({status:400}));
        await open("/logs");
        assert.equal(await page.textContent("#debug .log"), "Keine Protokolle gefunden");
        assert.equal(await page.textContent("#access .log"), "Protokollierung deaktiviert");
        assert.equal(await page.locator(".actions:visible").count(), 0);
        await page.unroute("**/api/log/debug");
        for (const [url, id] of [["/settings","btn-restart"], ["/settings/wifi","ap"]]) {
            await open(url);
            await page.click("#" + id);
            await page.waitForSelector("dialog[open]");
            await page.keyboard.press("Escape");
            await page.waitForSelector("dialog", {state:"detached"});
        }
        await page.setViewportSize({width:1100,height:800});
        await open("/settings/device");
        const tune = await page.locator("[name=buzzerTune]").boundingBox();
        const play = await page.locator("#play").boundingBox();
        assert.equal(play.height, tune.height);
        assert.equal(play.y, tune.y);
        await page.setViewportSize({width:390,height:844});
        await shot("device");
        const reset = page.locator("#reset");
        const resets = [];
        page.on("request", req => { if (req.url().endsWith("/api/reset")) resets.push(req.method()); });
        await reset.click();
        assert.equal(await page.locator("dialog").count(), 0);
        await page.mouse.down();
        await page.waitForFunction(() => parseFloat(document.querySelector("#reset").style.getPropertyValue("--remaining")) < 90);
        await page.mouse.up();
        assert.equal(await reset.evaluate(el => el.style.getPropertyValue("--remaining")), "");
        const started = Date.now();
        await page.mouse.down();
        await page.waitForFunction(() => parseFloat(document.querySelector("#reset").style.getPropertyValue("--remaining")) < 48);
        await shot("holding");
        await page.waitForSelector("dialog[open]");
        assert.ok(Date.now() - started >= 3000);
        await page.mouse.up();
        await shot("confirm");
        await page.click("dialog [value=cancel]");
        await reset.focus();
        await page.keyboard.down("Space");
        await page.waitForSelector("dialog[open]");
        await page.keyboard.up("Space");
        assert.deepEqual(resets, []);
        await page.click("dialog [value=confirm]");
        await page.waitForSelector("#notice:visible");
        assert.deepEqual(resets, ["POST"]);
        await open("/settings/device");
        await page.selectOption("[name=hcpProfile]", "gateway");
        assert.equal(await page.inputValue("[name=hcpAddress]"), "42");
        const downloading = page.waitForEvent("download");
        await page.click("#diagnose");
        const download = await downloading;
        assert.equal(download.suggestedFilename(),"PandaGarage-Diagnostics.zip");
        await page.unroute("**/api/log/access");
        if (process.env.PG_SHOTS) await download.saveAs(path.join(process.env.PG_SHOTS, "diagnostics.zip"));
        await page.click("#btn-save");
        await page.waitForSelector("#notice:visible");
        assert.equal(last.body.get("hcpAddress"),"42");
        assert.equal(last.body.get("hcpExpert"),"false");
        await open("/settings/device");
        await page.route("**/api/settings/device", route => route.fulfill({status:423}), {times:1});
        await page.click("#btn-save");
        await page.locator("#reset-warning").filter({hasText:"Werkseinstellungen"}).waitFor();
        assert.equal(await page.isEnabled("#btn-save"), true);
        await page.route("**/api/status", route => route.fulfill({
            json:fixtures.status, headers:{"X-Reset-Pending":"1"}
        }), {times:1});
        await open("/");
        await page.waitForSelector("#reset-warning");
        await page.waitForSelector("#btn-door-stop:enabled");
        await open("/captive");
        await page.click("#start");
        await page.click("#next");
        await page.click("#scan");
        await page.click("#networks button");
        assert.equal(await page.inputValue("[name=ssid]"),"WLAN <b>1</b>");
        await page.click("#connect");
        await page.waitForSelector("#finish");
        await page.evaluate(() => localStorage.setItem("token", "fixture"));
        await open("/settings/update");
        assert.equal(await page.locator("input[type=file]").count(), 1);
        assert.equal(await page.locator('[i18n="input-ota-firmware"]').innerText(), "Firmware (.bin)");
        await shot("update");
        const dialog = page.locator("#update-dialog");
        const image = {name:"test.bin",mimeType:"application/octet-stream",buffer:Buffer.from("test")};
        async function beginUpload(kind) {
            const form = page.locator('form[data-type="' + kind + '"]');
            await form.locator("input").setInputFiles(image);
            const pending = new Promise(resolve => { holdUpload = (res, body) => resolve({res, body}); });
            await form.locator("button").click();
            await page.waitForSelector('#upload-progress[value="100"]');
            const {res, body} = await pending;
            holdUpload = undefined;
            assert.equal(last.key, "ota/" + kind);
            assert.equal(last.headers.authorization, "fixture");
            assert.match(last.headers["content-type"], /^multipart\/form-data; boundary=/);
            assert.match(body, /name="file"; filename="test.bin"/);
            assert.equal(await page.textContent("#upload-percent"), "100%");
            assert.equal(await page.locator("form :enabled").count(), 0);
            assert.equal(await page.locator("#install-progress").getAttribute("value"), null);
            await page.keyboard.press("Escape");
            assert.ok(await dialog.isVisible());
            return res;
        }
        const connected = page.waitForResponse(r => r.url().endsWith("/api/events"));
        const rejected = await beginUpload("fw");
        await connected;
        send(stream, "ota-progress", 65);
        send(stream, "ota-progress", 100);
        await page.waitForSelector('#install-progress[value="65"]');
        assert.equal(await page.textContent("#install-status"), "65%");
        const dialogColors = () => page.evaluate(() => {
            const dialog = getComputedStyle(document.getElementById("update-dialog"));
            const panel = getComputedStyle(document.querySelector("form.panel"));
            return [dialog.backgroundColor, panel.backgroundColor, dialog.color, panel.color];
        });
        const light = await dialogColors();
        assert.equal(light[0], light[1]);
        assert.equal(light[2], light[3]);
        await shot("ota");
        await page.emulateMedia({colorScheme:"dark"});
        await page.waitForSelector('html[data-theme="dark"]');
        const dark = await dialogColors();
        assert.notEqual(dark[0], light[0]);
        assert.equal(dark[0], dark[1]);
        assert.equal(dark[2], dark[3]);
        assert.equal(await page.textContent("#install-status"), "65%");
        await shot("ota-dark");
        rejected.writeHead(423, {"X-Reset-Pending":"1"}).end();
        await page.waitForSelector("#update-close:visible");
        assert.ok(await page.locator("#update-message.error").isVisible());
        assert.ok(await page.locator("#reset-warning").isVisible());
        assert.equal(await page.locator("#install-progress").getAttribute("value"), "0");
        await page.click("#update-close");
        assert.ok(await page.locator("form[data-type=fw] button").isEnabled());
        await page.evaluate(() => { window.EventSource = undefined; });
        const wrong = await beginUpload("fw");
        wrong.writeHead(400).end(JSON.stringify({status:"invalid",error:"image"}));
        await page.waitForSelector("#update-close:visible");
        assert.match(await page.textContent("#update-message"), /HW-2/);
        await page.click("#update-close");
        const accepted = await beginUpload("fw");
        accepted.end(JSON.stringify({status:"restarting"}));
        await page.waitForSelector('#install-progress[value="100"]');
        assert.ok(await page.locator("#update-close").isHidden());
        assert.match(await page.textContent("#update-message"), /\(\d s\)/);
        await shot("ota-complete");

        // The published version is informational when no compatible image is offered.
        for (const [state, published_tag] of [["current","1.9.9"], ["no_asset","v2.1.1"]]) {
            githubState = {state, published_tag};
            await open("/settings/update");
            await page.waitForSelector("#github-refresh:enabled");
            await page.locator("#firmware-current").filter({hasText:"2.0.0"}).waitFor();
            assert.equal(await page.textContent("#firmware-latest"), published_tag);
            assert.ok(await page.locator("#github-install").isHidden());
            assert.equal(await page.locator("#github-update-status.available").count(), 0);
        }
        githubState = {state:"available", tag:"2.0.0", reinstall:true};
        await open("/settings/update");
        await page.waitForSelector("#github-install:enabled");
        assert.equal(await page.textContent("#firmware-latest"), "2.0.0");
        assert.equal(await page.textContent("#github-install"), await page.evaluate(() => t("ota-github-reinstall")));
        assert.ok(await page.locator("#github-update-status").isHidden());
        assert.ok(await page.locator("#release-notes").isHidden());
        await page.click("#github-install");
        assert.ok(await page.locator("#release-empty").isVisible());
        assert.equal(await page.textContent("#release-confirm"), await page.textContent("#github-install"));
        await page.click("#release-cancel");
        assert.equal(githubPost, undefined);
        githubState = {state:"available", tag:"2.1.0", reinstall:false,
            notes:"## Changes\n**Fixed** [details](https://example.org) <script>bad()</script> ![tracker](https://example.org/pixel)"};
        await page.click("#github-refresh");
        await page.waitForSelector("#github-update-status.available");
        assert.equal(await page.textContent("#firmware-latest"), "2.1.0");
        assert.equal(await page.textContent("#github-install"), await page.evaluate(() => t("btn-update")));
        assert.ok(await page.locator("#release-notes").isHidden());
        await page.click("#github-install");
        await page.waitForSelector("#release-dialog #release-notes strong");
        assert.equal(refreshes, 1);
        assert.equal(await page.textContent("#release-notes strong"), "Fixed");
        assert.equal(await page.locator("#release-notes img,#release-notes script").count(), 0);
        assert.equal(await page.getAttribute("#release-notes a", "rel"), "noopener noreferrer");
        assert.equal(await page.textContent("#release-version"), "2.1.0");
        assert.equal(await page.textContent("#release-confirm"), await page.textContent("#github-install"));
        await page.keyboard.press("Escape");
        await page.waitForSelector("#release-dialog", {state:"hidden"});
        assert.equal(githubPost, undefined);
        const firstGithub = page.waitForResponse(r => r.url().endsWith("/api/ota/github") && r.request().method() === "POST");
        await page.click("#github-install");
        assert.equal(githubPost, undefined);
        await page.click("#release-confirm");
        await firstGithub;
        await page.waitForSelector("#update-dialog:visible");
        assert.ok(await page.locator("#upload-progress").isHidden());
        assert.deepEqual(githubPost, {tag:"2.1.0", authorization:"fixture"});
        githubState = {state:"install_failed", tag:"2.1.0"};
        await page.waitForSelector("#update-close:visible");
        assert.ok(await page.locator("#update-message.error").isVisible());
        await page.click("#update-close");
        githubPost = undefined;
        const retryGithub = page.waitForResponse(r => r.url().endsWith("/api/ota/github") && r.request().method() === "POST");
        await page.click("#github-install");
        assert.equal(githubPost, undefined);
        await page.click("#release-confirm");
        await retryGithub;
        assert.deepEqual(githubPost, {tag:"2.1.0", authorization:"fixture"});
        githubState = {state:"staged"};
        await page.waitForSelector('#install-progress[value="100"]');
        githubState = undefined;

        await open("/settings/backup");
        await shot("backup");
        page.setDefaultTimeout(15000);
        const passphrase = "example-test-ä";
        assert.ok(await page.isChecked("#encrypt"));
        await page.fill("#admin","example");
        await page.fill("#password", passphrase);
        await page.fill("#repeat", passphrase + "!");
        await page.click("#export .primary");
        await page.waitForSelector("#notice.error:visible");
        assert.equal(backupRequests.length,0);
        await page.fill("#repeat",passphrase);
        async function downloadFile(plain) {
            const wait = page.waitForEvent("download");
            await page.click("#export .primary");
            if (plain) await page.click("dialog [value=confirm]");
            const download = await wait;
            assert.match(download.suggestedFilename(), /^PandaGarage-Backup-Garage-.*\.json$/);
            return fs.readFileSync(await download.path(),"utf8");
        }
        const encrypted = await downloadFile(false);
        assert.ok(!encrypted.includes("wifi-fixture") && !encrypted.includes(passphrase));
        assert.equal(backupRequests[0].headers.authorization,"fixture");
        assert.equal(loginMode, "temporary");
        assert.deepEqual(backupRequests[0].body,{});
        await page.fill("#admin","example");
        await page.uncheck("#encrypt");
        assert.ok(await page.isVisible("#plaintext"));
        const plain = JSON.parse(await downloadFile(true));
        assert.deepEqual(plain.data.settings, snapshot.settings);
        assert.ok(await page.isChecked("#encrypt"));
        const select = async data => {
            await page.setInputFiles("#file",{name:"backup.json",mimeType:"application/json",buffer:Buffer.from(data)});
        };
        await page.fill("#admin","example");
        await select(JSON.stringify({...plain,sha256:"invalid"}));
        await page.click("#review");
        await page.waitForSelector("#notice.error:visible");
        assert.equal(backupRequests.length,2);
        await select(encrypted);
        await page.fill("#unlock","wrong-example");
        await page.click("#review");
        await page.waitForSelector("#notice.error:visible");
        assert.equal(backupRequests.length,2);
        await page.fill("#unlock",passphrase);
        await page.click("#review");
        await page.waitForSelector("#preview:visible");
        assert.equal(await page.textContent("#device-name"),"Garage");
        assert.deepEqual(backupRequests[2].body.data.settings, snapshot.settings);
        assert.ok(!JSON.stringify(backupRequests).includes(passphrase));
        assert.ok(!(await page.innerText("body")).includes("wifi-fixture"));
        await shot("backup-preview");
        await page.uncheck("#groups [value=wifi]");
        await page.click("#apply");
        await page.click("dialog [value=cancel]");
        assert.equal(backupRequests.length,3);
        await page.click("#apply");
        await page.click("dialog [value=confirm]");
        await page.waitForSelector('[i18n="backup-trial"]');
        assert.deepEqual(backupRequests[3].body.groups,["device","ha","sensors","drive","security"]);
        await open("/captive");
        await page.click("#restore-link");
        await page.waitForSelector("body:not(.loading)");
        assert.ok(await page.isHidden("#export") && await page.isHidden("#login-field"));
        await select(JSON.stringify(plain));
        await page.click("#review");
        await page.click("#apply");
        await page.click("dialog [value=confirm]");
        await page.waitForSelector('[i18n="backup-trial"]');
        assert.equal(backupRequests[5].headers.authorization,undefined);
        assert.equal(backupRequests[5].body.groups.length,6);
        assert.deepEqual(backupRequests[5].body.data.settings,snapshot.settings);
        page.setDefaultTimeout(4000);
        await page.evaluate(() => localStorage.removeItem("token"));
        await page.setViewportSize({width:320,height:680});
        githubState = {state:"available", tag:"v2.2.0", notes:"## Changes\n" + "Long notes\n\n".repeat(80)};
        for (const lang of ["de","en","es","it","fr","nl"]) {
            await page.evaluate(lang => localStorage.setItem("lang",lang),lang);
            for (const url of ["/","/auth","/404","/captive","/info","/logs","/settings","/settings/device","/settings/ha","/settings/security","/settings/wifi","/settings/update","/settings/backup","/captive/restore"]) {
                await open(url);
                assert.equal(await scheme(), "dark");
                assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
                if (url === "/info") await page.check("#hcp-expert-mode");
                if (url === "/settings/update") {
                    await page.click("#github-install");
                    assert.ok(await page.locator("#release-notes").evaluate(n => n.scrollHeight > n.clientHeight));
                    assert.ok(await page.locator("#release-confirm").evaluate(n => n.getBoundingClientRect().bottom <= innerHeight));
                }
                const issues = await page.evaluate(() => [...document.querySelectorAll("body,main,button,nav a,.panel,[i18n]")].filter(el =>
                    el.scrollWidth > el.clientWidth + 2 && el.clientWidth > 0 ||
                    el.hasAttribute("i18n") && el.textContent === el.getAttribute("i18n")).map(el=>el.outerHTML.slice(0,110)));
                assert.deepEqual(issues,[],lang+" "+url+" "+JSON.stringify(issues));
            }
        }
        failure = "settings/device";
        await open("/settings/device");
        assert.equal(await page.locator("#btn-save").count(),0);
        await page.evaluate(() => localStorage.setItem("token", "Bearer expired"));
        failure = "auth";
        await open("/settings/security");
        await page.waitForURL("**/auth?**");
        assert.equal(await page.evaluate(() => localStorage.getItem("token")), null);
        failure = "session-limit";
        await page.fill("#auth_login","example");
        await page.click("#btn-login");
        await page.waitForSelector("#notice.error:visible");
        assert.equal(await page.textContent("#notice"), await page.evaluate(() => t("session-limit")));
        failure = null;
        fixtures.auth = {token:"Bearer browser-session", expiresIn:43200};
        await page.fill("#auth_login","example");
        await page.click("#btn-login");
        await page.waitForURL("**/settings/security");
        assert.equal(loginMode, "1");
        assert.equal(await page.evaluate(() => localStorage.getItem("token")),fixtures.auth.token);
        await open("/settings");
        await page.click("#btn-logout");
        await page.waitForURL("**/auth");
        assert.equal(logoutToken,fixtures.auth.token);
        assert.equal(await page.evaluate(() => localStorage.getItem("token")),null);
        assert.deepEqual(errors,[]);
        console.log("WebUI browser checks passed");
    } finally { await browser.close(); }
}

test().catch(error => {console.error(error); process.exitCode = 1;}).finally(() => server.close());
