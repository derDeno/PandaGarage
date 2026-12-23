#include "app.h"
#include "runtime.h"
#include "release.h"
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/queue.h>
#include <ctime>

namespace release {
namespace {
struct Result { Tag tag; bool ok; };
QueueHandle_t results;
constexpr int64_t maxBody = 256 * 1024;

class Body {
    esp_http_client_handle_t client;
    const int64_t deadline = esp_timer_get_time() + 20000000;
    char buffer[512];
    int cursor = 0, count = 0, total = 0;
    bool ended = false;
public:
    explicit Body(esp_http_client_handle_t http) : client(http) {}
    int read() {
        if (ended) return -1;
        if (cursor == count) {
            ended = true;
            if (busy() || esp_timer_get_time() > deadline) return -1;
            count = esp_http_client_read(client, buffer, sizeof(buffer));
            cursor = 0;
            if (count <= 0 || (total += count) > maxBody) return -1;
            ended = false;
        }
        return static_cast<unsigned char>(buffer[cursor++]);
    }
    bool complete() {
        int c;
        while ((c = read()) >= 0)
            if (c != '\r' && c != '\n' && c != '\t' && c != ' ') return false;
        return count == 0 && total <= maxBody && esp_http_client_is_complete_data_received(client);
    }
};

bool fetch(Tag &tag) {
    esp_http_client_config_t config{};
    config.url = "https://api.github.com/repos/derDeno/PandaGarage/releases/latest";
    config.user_agent = "PandaGarage";
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.timeout_ms = 6000;
    config.disable_auto_redirect = true;
    auto http = esp_http_client_init(&config);
    if (!http) return false;
    Body body(http);
    bool ok = false;
    if (esp_http_client_open(http, 0) == ESP_OK) {
        auto size = esp_http_client_fetch_headers(http);
        if (size >= 0 && size <= maxBody && esp_http_client_get_status_code(http) == 200)
            ok = parse(body, tag) && body.complete();
    }
    esp_http_client_cleanup(http);
    return ok;
}

void check(void *) {
    Result result{};
    result.ok = fetch(result.tag);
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
