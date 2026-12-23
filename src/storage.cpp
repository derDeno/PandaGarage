#include "app.h"
#include "policy.h"
#include "runtime.h"
#include "storage.h"
#include <esp_app_format.h>
#include <algorithm>
#include <esp_littlefs.h>
#include <esp_ota_ops.h>
#include <esp_timer.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <sys/stat.h>
#include <lwip/sockets.h>

namespace {
struct Entry {
    uint32_t generation;
    bool access, urgent;
    char line[180];
};
QueueHandle_t logs;
SemaphoreHandle_t fileLock;
bool downloading[2]{};
struct LogPaths { const char *current, *previous; };
constexpr LogPaths paths[] = {
    {"/logs/log.csv", "/logs/log.previous.csv"},
    {"/logs/log-access.txt", "/logs/log-access.previous.txt"}
};
policy::LogHistory history;

bool clearFiles(bool access) {
    return history.clear(storageMounted(), access, [access] {
        const auto &p = paths[access];
        bool first = remove(p.current) == 0 || errno == ENOENT;
        bool second = remove(p.previous) == 0 || errno == ENOENT;
        return first && second;
    });
}

// Coalesce short bursts of informational messages into one open/close.
// Access and warning entries end the collection window immediately.
void logTask(void *) {
    Entry batch[6];
    while (xQueueReceive(logs, &batch[0], portMAX_DELAY)) {
        size_t count = 1;
        const auto start = xTaskGetTickCount();
        while (count < 6 && !batch[count - 1].urgent) {
            const auto elapsed = xTaskGetTickCount() - start;
            if (elapsed >= pdMS_TO_TICKS(200) ||
                !xQueueReceive(logs, &batch[count], pdMS_TO_TICKS(200) - elapsed)) break;
            ++count;
        }
        xSemaphoreTake(fileLock, portMAX_DELAY);
        FILE *file = nullptr;
        bool access = false;
        size_t used = 0;
        auto closeFile = [&] {
            if (file && fclose(file)) ++runtime::droppedLogs;
            file = nullptr;
        };
        for (size_t i = 0; i < count; ++i) {
            const auto &entry = batch[i];
            const auto &p = paths[entry.access];
            const size_t length = strlen(entry.line);
            if (file && (access != entry.access || policy::rotate(used, length))) closeFile();
            while (history.writable(busy(), entry.access, entry.generation)) {
                if (!file) {
                    struct stat st{};
                    used = stat(p.current, &st) == 0 ? st.st_size : 0;
                    access = entry.access;
                    if (policy::rotate(used, length)) {
                        if (downloading[access]) {
                            xSemaphoreGive(fileLock);
                            vTaskDelay(pdMS_TO_TICKS(100));
                            xSemaphoreTake(fileLock, portMAX_DELAY);
                            continue;
                        }
                        if (rename(p.current, p.previous)) { ++runtime::droppedLogs; break; }
                        used = 0;
                    }
                    file = fopen(p.current, "a");
                }
                if (!file || fprintf(file, "%s\n", entry.line) < 0) ++runtime::droppedLogs;
                else used += length + 1;
                break;
            }
        }
        closeFile();
        xSemaphoreGive(fileLock);
        runtime::sample(runtime::Log);
    }
}

class UploadReader {
    httpd_req_t *req;
    const UploadDeadline &deadline;
    int fd;
public:
    UploadReader(httpd_req_t *r, const UploadDeadline &limit) : req(r), deadline(limit), fd(httpd_req_to_sockfd(r)) {}
    ~UploadReader() {
        timeval normal{3, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &normal, sizeof(normal));
    }
    bool receive(char *out, size_t count) {
        return policy::receive(out, count, deadline.end, [&](char *dst, size_t n) {
            const auto remaining = deadline.end - esp_timer_get_time();
            if (remaining <= 0) return -1;
            if (remaining < 3 * policy::second) {
                timeval timeout{};
                timeout.tv_sec = remaining / policy::second;
                timeout.tv_usec = std::max<int64_t>(1000, remaining % policy::second);
                if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout))) return -1;
            }
            return httpd_req_recv(req, dst, n);
        }, esp_timer_get_time);
    }
};

class Writer {
    const UploadDeadline &deadline;
    const esp_partition_t *target = nullptr;
    esp_ota_handle_t ota = 0;
    size_t position = 0;
public:
    explicit Writer(const UploadDeadline &limit) : deadline(limit) {}
    ~Writer() {
        if (ota) esp_ota_abort(ota);
    }

    bool begin(size_t size, std::string_view first) {
        target = esp_ota_get_next_update_partition(nullptr);
        constexpr size_t offset = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
        if (!target || target->size != Upload::slotSize || size > target->size ||
            first.size() < offset + sizeof(esp_app_desc_t) || uint8_t(first.front()) != 0xe9)
            return false;
        esp_app_desc_t desc{};
        memcpy(&desc, first.data() + offset, sizeof(desc));
        if (desc.magic_word != ESP_APP_DESC_MAGIC_WORD ||
            strncmp(desc.project_name, esp_app_get_description()->project_name, sizeof(desc.project_name)))
            return false;
        return deadline.canStart() && esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &ota) == ESP_OK;
    }

    bool write(const void *data, size_t size) {
        if (!deadline.canStart() || size > target->size - position ||
            esp_ota_write(ota, data, size) != ESP_OK) return false;
        position += size;
        return true;
    }

    bool finish() {
        if (!deadline.canStart()) return false;
        esp_app_desc_t desc{};
        auto result = esp_ota_end(ota);
        ota = 0;
        return result == ESP_OK && esp_ota_get_partition_description(target, &desc) == ESP_OK &&
               !strncmp(desc.project_name, esp_app_get_description()->project_name, sizeof(desc.project_name)) &&
               deadline.canStart() && esp_ota_set_boot_partition(target) == ESP_OK;
    }
};
} // namespace

static const esp_partition_t *logPartition() {
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_LITTLEFS, "logs");
}

bool layoutValid() {
    const auto *a = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
    const auto *b = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
    const auto *p = logPartition();
    return a && b && p && a->address == 0x10000 && b->address == 0x380000 &&
           a->size == Upload::slotSize && b->size == Upload::slotSize &&
           p->address == 0x6f0000 && p->size == 0x100000;
}

bool storageMounted() { return fileLock && esp_littlefs_mounted("logs"); }

bool clearLogs() {
    // Only an explicit journalled factory reset may erase an unreadable volume.
    if (!storageMounted()) {
        const auto *p = logPartition();
        return layoutValid() && p && esp_partition_erase_range(p, 0, p->size) == ESP_OK;
    }
    xSemaphoreTake(fileLock, portMAX_DELAY);
    const bool success = policy::clearHistory(true, clearFiles);
    xSemaphoreGive(fileLock);
    return success;
}

bool initStorage() {
    fileLock = xSemaphoreCreateMutex();
    if (!fileLock) return false;
    esp_vfs_littlefs_conf_t fs{};
    fs.base_path = "/logs";
    fs.partition_label = "logs";
    if (esp_vfs_littlefs_register(&fs) == ESP_OK) return true;
    // A blank factory device has no filesystem. Preserve a damaged volume
    // on normal boots and keep serving the embedded UI without file logging.
    const auto *p = logPartition();
    if (!p) return false;
    uint8_t block[1024];
    for (size_t pos = 0; pos < p->size; pos += sizeof(block)) {
        if (esp_partition_read(p, pos, block, sizeof(block)) != ESP_OK) return false;
        for (auto byte : block) if (byte != 0xff) return false;
    }
    fs.format_if_mount_failed = true;
    return esp_vfs_littlefs_register(&fs) == ESP_OK;
}

void startLogs() {
    if (!storageMounted() || (!settings.logLevel && !settings.accessLog)) return;
    logs = xQueueCreate(12, sizeof(Entry));
    if (logs && xTaskCreatePinnedToCore(logTask, "log", 5120, nullptr, 1, nullptr, 0) != pdPASS) {
        vQueueDelete(logs);
        logs = nullptr;
    }
}

void recordLog(const char *source, const char *message, int level) {
    if (!logs || busy() || (level ? !settings.logLevel || level < settings.logLevel : !settings.accessLog))
        return;
    if (level && settings.mqtt) rememberLog(source, message, level);
    Entry entry{};
    entry.access = !level;
    entry.urgent = entry.access || level >= 3;
    entry.generation = history.generation[entry.access];
    time_t now = time(nullptr);
    tm date{};
    gmtime_r(&now, &date);
    char stamp[24];
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &date);
    if (entry.access) snprintf(entry.line, sizeof(entry.line), "[%s] - [%s] - %s", stamp, source, message);
    else snprintf(entry.line, sizeof(entry.line), "%s;%d;%s;%s", stamp, level, source, message);
    if (!xQueueSend(logs, &entry, 0)) ++runtime::droppedLogs;
}

bool disableAccessLog() {
    if (!fileLock) return false;
    xSemaphoreTake(fileLock, portMAX_DELAY);
    // Drop writes that were queued before the setting changed.
    bool ok = history.disableAccess(storageMounted(), clearFiles);
    xSemaphoreGive(fileLock);
    return ok;
}

esp_err_t logRequest(httpd_req_t *req, bool access) {
    if (!storageMounted()) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Log storage unavailable");
    xSemaphoreTake(fileLock, portMAX_DELAY);
    if (req->method == HTTP_DELETE) {
        bool ok = clearFiles(access);
        xSemaphoreGive(fileLock);
        return ok ? httpd_resp_sendstr(req, "{}") : httpd_resp_send_500(req);
    }
    // Snapshot both generations, then let logging continue while the client reads.
    const auto &p = paths[access];
    FILE *files[] = {fopen(p.previous, "r"), fopen(p.current, "r")};
    downloading[access] = files[0] || files[1];
    xSemaphoreGive(fileLock);
    httpd_resp_set_type(req, access ? "text/plain" : "text/csv");
    if (!files[0] && !files[1]) return httpd_resp_send(req, "", 0);
    char chunk[1024];
    esp_err_t result = ESP_OK;
    for (auto *file : files) {
        if (!file) continue;
        while (result == ESP_OK) {
            size_t n = fread(chunk, 1, sizeof(chunk), file);
            if (!n) break;
            result = httpd_resp_send_chunk(req, chunk, n);
        }
        fclose(file);
    }
    xSemaphoreTake(fileLock, portMAX_DELAY);
    downloading[access] = false;
    xSemaphoreGive(fileLock);
    return result == ESP_OK ? httpd_resp_send_chunk(req, nullptr, 0) : result;
}

UploadResult installUpload(httpd_req_t *req, void (*progress)(int)) {
    char type[128], data[Upload::chunk];
    Upload upload;
    const UploadDeadline deadline(esp_timer_get_time, policy::uploadWindow, PandaHCP::pauseStillIdle);
    UploadReader reader(req, deadline);
    if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK)
        return UploadResult::Invalid;
    const auto prepared = upload.prepare(req->content_len, type, data, reader, [&] { return beginUpdate(deadline); });
    if (prepared != UploadResult::Success) return prepared;
    const size_t size = upload.size;
    const bool success = [&] {
        Writer writer(deadline);
        size_t sent = sizeof(data) - upload.body;
        if (!writer.begin(size, {data + upload.body, sent}) || !writer.write(data + upload.body, sent))
            return false;
        int previous = 0;
        while (sent < size) {
            size_t n = std::min(sizeof(data), size - sent);
            if (!reader.receive(data, n) || !writer.write(data, n)) return false;
            sent += n;
            int percent = int(sent * 100 / size);
            if (percent >= previous + 5 && percent < 100) progress(previous = percent);
        }
        size_t remaining = upload.total - size + upload.trailer.size();
        if (!reader.receive(data, remaining)) return false;
        std::string_view tail(data, remaining);
        if (!upload.complete(tail)) {
            if (upload.total > Upload::slotSize || !upload.complete(tail.substr(2)) || !writer.write(data, 2)) return false;
        }
        return writer.finish();
    }();
    progress(success ? 100 : -1);
    finishMaintenance(success);
    return success ? UploadResult::Success : UploadResult::Invalid;
}
