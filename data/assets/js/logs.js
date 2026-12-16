"use strict";

function renderLog(target, type, text) {
    const rows = text.trim().split(/\r?\n/).reverse();
    const list = document.createDocumentFragment();
    for (const line of rows) {
        if (!line) continue;
        const row = document.createElement("div");
        const match = type === "debug" && line.match(/^([^;]+);([0-4]);([^;]*);(.*)$/);
        if (match) {
            const [, time, level, tag, message] = match;
            const badge = document.createElement("b");
            badge.textContent = ["—","Debug","Info","Warning","Error"][level];
            badge.className = "level" + level;
            const data = document.createElement("span");
            data.textContent = message.replace(/^"(.*)"$/, "$1").replace(/""/g, '"');
            row.append(time + " ", badge, " " + tag, data);
        } else {
            row.textContent = line;
        }
        list.append(row);
    }
    const empty = !list.childElementCount;
    target.replaceChildren(empty ? t("text-no-logs") : list);
    target.classList.remove("busy");
    target.nextElementSibling.hidden = empty;
    target.nextElementSibling.querySelector("button").disabled = empty;
}

ready.then(async ok => {
    if (!ok) return;
    for (const type of ["debug", "access"]) {
        const target = $(type).querySelector(".log");
        const button = $(type).querySelector("button");
        const path = "log/" + type;
        try {
            renderLog(target, type, await api(path));
        } catch (error) {
            renderLog(target, type, "");
            if (error.status === 400) target.textContent = t("log-disabled");
            else if (error.status !== 404) target.textContent = t("request-failed");
        }
        button.onclick = async () => {
            if (!await confirmAction(button.textContent)) return;
            button.disabled = true;
            try {
                await api(path, null, "DELETE");
                renderLog(target, type, "");
                notice(t("alert-logs"));
            } catch (error) {
                button.disabled = false;
                failed(error);
            }
        };
    }
});
