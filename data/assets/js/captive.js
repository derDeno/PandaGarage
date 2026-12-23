"use strict";

ready.then(ok => {
    if (!ok) return;
    getData("setup/1").then(data => { $("restore-link").hidden = !data.allowRestore; }).catch(() => {});
    const steps = document.querySelectorAll("main .panel > :not(progress)");
    const wifi = $("wifi").elements;
    function step(index) {
        steps.forEach((section, i) => section.hidden = i !== index);
        $("steps").value = index + 1;
        notice();
        window.scrollTo(0, 0);
    }
    function listen(path, complete, onNetwork) {
        return new Promise((resolve, reject) => {
            const stream = new EventSource("/api/network-" + path);
            const timeout = setTimeout(fail, 35000);
            function close() {
                clearTimeout(timeout);
                stream.close();
            }
            function fail() {
                close();
                reject(Error(path));
            }
            stream.onerror = fail;
            stream.addEventListener(complete, event => {
                close();
                try { resolve(JSON.parse(event.data)); } catch (error) { reject(error); }
            });
            if (onNetwork) stream.addEventListener("network-found", event => {
                try { onNetwork(JSON.parse(event.data)); } catch { fail(); }
            });
        });
    }
    $("start").onclick = () => action($("start"), async () => {
        $("device").elements.name.value = (await getData("setup/1")).name || "";
        step(1);
    });
    $("device").onsubmit = event => {
        event.preventDefault();
        action($("next"), async () => {
            const name = $("device").elements.name.value.trim();
            if (name.length < 3) return notice(t("invalid-name"), true);
            await api("setup/1", {name, lang:language});
            step(2);
        });
    };
    $("scan").onclick = () => action($("scan"), async () => {
        $("networks").replaceChildren();
        $("scan").classList.add("busy");
        $("connect").disabled = true;
        try {
            await api("setup/2");
            await listen("scan", "scan-finished", network => {
                if (!network.ssid) return;
                const button = document.createElement("button");
                button.textContent = network.ssid + " (" + network.rssi + " dBm)";
                button.onclick = () => {
                    wifi.ssid.value = network.ssid;
                    wifi.pwd.value = "";
                    wifi.pwd.focus();
                };
                $("networks").append(button);
            });
        } finally {
            $("scan").classList.remove("busy");
            $("connect").disabled = false;
        }
    });
    $("wifi").onsubmit = event => {
        event.preventDefault();
        action($("connect"), async () => {
            $("scan").disabled = true;
            const ssid = wifi.ssid.value;
            notice(t("text-verify-connection"));
            try {
                await api("setup/2", {ssid, pwd:wifi.pwd.value});
                const result = await listen("test", "network-test-result");
                if (result.status !== "connected") return notice(t("text-connection-failed"), true);
                const info = await getData("setup/3");
                $("ssid").textContent = ssid;
                $("ip").textContent = info.ip;
                $("pwd").textContent = info.pwd;
                step(3);
            } finally { $("scan").disabled = false; }
        });
    };
    $("finish").onclick = async () => {
        $("finish").disabled = true;
        try {
            await api("setup/4", null);
            notice(t("title-restarting"));
        } catch (error) {
            failed(error);
            $("finish").disabled = false;
        }
    };
    step(0);
});
