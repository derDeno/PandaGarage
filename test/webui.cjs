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
    info:{name:"PandaGarage", rssi:-65, ip:"192.168.1.30", mac:"12:34:56:78:9A:BC",
        uptime:1234567, time:1797378900, restartReason:"Power on", version_fw:"1.0.0", version_fs:"1.0.0",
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
    "setup/1":{name:"PandaGarage"}, "setup/3":{ip:"192.168.1.30",pwd:"example"}
};
let stream, last, failure;
const send = (res, type, data) => res.write("event: " + type + "\ndata: " + JSON.stringify(data) + "\n\n");
const server = http.createServer(async (req, res) => {
    const url = new URL(req.url, "http://localhost").pathname;
    if (!url.startsWith("/api/")) {
        const name = url === "/" || url === "/settings" ? url + "/index.html" : url.includes(".") ? url : url + ".html";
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
        last = {key, body:new URLSearchParams(body), headers:req.headers};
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
                .filter(animation => animation.transitionProperty === "opacity")
                .map(animation => animation.finished)));
            await page.screenshot({path:path.join(process.env.PG_SHOTS, name + ".png"),fullPage:true});
        }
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
        await shot("desktop");
        await page.setViewportSize({width:390,height:844});
        await shot("mobile");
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
        send(stream,"door",{door:{statusFresh:false,state:"not connected"}});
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
        await page.waitForSelector("#hcp-faults[open]");
        await shot("info");
        await page.check("#hcp-expert-mode");
        await page.waitForSelector("#hcp-read-statistics:visible");
        assert.ok(await page.locator("tr").filter({hasText:"3010SN"}).count());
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
        await open("/captive");
        await page.click("#start");
        await page.click("#next");
        await page.click("#scan");
        await page.click("#networks button");
        assert.equal(await page.inputValue("[name=ssid]"),"WLAN <b>1</b>");
        await page.click("#connect");
        await page.waitForSelector("#finish");
        await open("/settings/update");
        await page.locator("input[type=file]").first().setInputFiles({name:"test.bin",mimeType:"application/octet-stream",buffer:Buffer.from("test")});
        await page.click("form button:enabled");
        await page.waitForSelector("#notice:visible");
        assert.equal(last.key,"ota/fw");
        await page.setViewportSize({width:320,height:680});
        for (const lang of ["de","en","es","it","fr","nl"]) {
            await page.evaluate(lang => localStorage.setItem("lang",lang),lang);
            for (const url of ["/","/auth","/404","/captive","/info","/logs","/settings","/settings/device","/settings/ha","/settings/security","/settings/wifi","/settings/update"]) {
                await open(url);
                if (url === "/info") await page.check("#hcp-expert-mode");
                const issues = await page.evaluate(() => [...document.querySelectorAll("body,main,button,nav a,.panel,[i18n]")].filter(el =>
                    el.scrollWidth > el.clientWidth + 2 && el.clientWidth > 0 ||
                    el.hasAttribute("i18n") && el.textContent === el.getAttribute("i18n")).map(el=>el.outerHTML.slice(0,110)));
                assert.deepEqual(issues,[],lang+" "+url+" "+JSON.stringify(issues));
            }
        }
        failure = "settings/device";
        await open("/settings/device");
        assert.equal(await page.locator("#btn-save").count(),0);
        failure = "auth";
        await open("/settings/security");
        await page.waitForURL("**/auth?**");
        failure = null;
        await page.fill("#auth_login","example");
        await page.click("#btn-login");
        await page.waitForURL("**/settings/security");
        assert.equal(await page.evaluate(() => localStorage.getItem("token")),"fixture");
        assert.deepEqual(errors,[]);
        console.log("WebUI browser checks passed");
    } finally { await browser.close(); }
}

test().catch(error => {console.error(error); process.exitCode = 1;}).finally(() => server.close());
