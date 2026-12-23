#include "app.h"
#include "runtime.h"
#include "release.h"
#include "pandacore/github_ota.hpp"
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/queue.h>
#include <ctime>

namespace release {
namespace {
struct Result { Tag tag; bool ok; };
QueueHandle_t results;
void check(void *) {
    Result result{};
    pandacore::github_ota::Release offer;
    using pandacore::github_ota::Check;
    const auto checked = pandacore::github_ota::check(
        {repository, "", firmwareAsset}, firmwareVersion(), offer);
    if (checked == Check::available || checked == Check::reinstall) {
        result.ok = strlcpy(result.tag.value, offer.tag.c_str(), sizeof(result.tag.value)) < sizeof(result.tag.value);
    } else if (checked == Check::current || checked == Check::no_asset || checked == Check::no_release) {
        result.ok = true;
    }
    runtime::sample(runtime::Release);
    xQueueOverwrite(results, &result);
    vTaskDelete(nullptr);
}
} // namespace

// Called only by the publisher. Keep a single result slot between HTTPS checks.
bool take(Tag &result) {
    static int64_t due = 0;
    static bool running = false;
    const auto now = esp_timer_get_time();
    if (running) {
        Result fetched;
        if (!xQueueReceive(results, &fetched, 0)) return false;
        running = false;
        due = now + (fetched.ok ? day : retry);
        if (fetched.ok) {
            result = fetched.tag;
            return true;
        }
        ESP_LOGW("release", "Release check failed, keeping previous version");
    }
    if (now < due || busy() || !mqttConnected() || !networkOnline()) return false;
    if (time(nullptr) < 1704067200) {
        due = now + 10000000;
        return false;
    }
    if (!results) results = xQueueCreate(1, sizeof(Result));
    running = results && xTaskCreatePinnedToCore(check, "release", 8192, nullptr, 1, nullptr, 0) == pdPASS;
    if (!running) {
        due = now + retry;
        ESP_LOGW("release", "Could not start release check");
    }
    return false;
}
} // namespace release
