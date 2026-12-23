#include "app.h"
#include "policy.h"
#include "runtime.h"
#include "wifi_settings.h"
#include "captive_dns.h"
#include "pandacore/wifi_station.hpp"
#include <esp_attr.h>
#include <esp_system.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_netif_sntp.h>
#include <esp_wifi.h>
#include <freertos/event_groups.h>
#include <mdns.h>
#include <lwip/sockets.h>

esp_netif_t *station;
namespace {
// Only a requested software reboot may consume this one-shot request.
struct Request {
    uint32_t magic;
    char ssid[33], password[65];
};
constexpr uint32_t requestMagic = 0x47525731;
RTC_NOINIT_ATTR Request nextBoot;
Request trial{};
EventGroupHandle_t state;
std::atomic<bool> stationConnected{false};
constexpr EventBits_t online = BIT0, disconnected = BIT1;

// The default IDF DHCP server advertises the AP address as the DNS server.
// Bind to that interface as well as its IP while STA credentials are tested.
void captiveDns(void *context) {
    auto *ap = static_cast<esp_netif_t *>(context);
    for (;;) {
        while (!esp_netif_is_netif_up(ap)) vTaskDelay(pdMS_TO_TICKS(20) + 1);
        esp_netif_ip_info_t info{};
        struct ifreq iface{};
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(53);
        int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd >= 0 && esp_netif_get_ip_info(ap, &info) == ESP_OK && info.ip.addr &&
            esp_netif_get_netif_impl_name(ap, iface.ifr_name) == ESP_OK &&
            captive::ready(esp_netif_is_netif_up(ap), iface.ifr_name) &&
            setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &iface, sizeof(iface)) == 0) {
            local.sin_addr.s_addr = info.ip.addr;
            if (bind(fd, reinterpret_cast<sockaddr *>(&local), sizeof(local)) == 0) {
                uint8_t packet[512];
                captive::listening = true;
                for (;;) {
                    sockaddr_in peer{};
                    socklen_t len = sizeof(peer);
                    auto *address = reinterpret_cast<sockaddr *>(&peer);
                    int n = recvfrom(fd, packet, sizeof(packet), 0, address, &len);
                    if (n < 0) break;
                    ++captive::queries;
                    size_t size = captive::answer(packet, n, sizeof(packet), info.ip.addr);
                    if (!size) continue;
                    if (sendto(fd, packet, size, 0, address, len) != static_cast<int>(size))
                        ++captive::sendErrors;
                    else captive::countReply(packet, size);
                }
                captive::listening = false;
            }
        }
        if (fd >= 0) close(fd);
        ESP_LOGW("wifi", "Retrying setup DNS");
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void onEvent(void *, esp_event_base_t base, int32_t id, void *) {
    using policy::LinkEvent;
    LinkEvent event;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) event = LinkEvent::Connected;
    else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) event = LinkEvent::LostAddress;
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) event = LinkEvent::Disconnected;
    else return;

    const auto action = policy::linkEvent(stationConnected, event);
    stationConnected = action.online;
    if (action.online) {
        xEventGroupClearBits(state, disconnected);
        xEventGroupSetBits(state, online);
    } else if (action.reconnect) {
        xEventGroupClearBits(state, online);
        if (action.disassociate) esp_wifi_disconnect();
        xEventGroupSetBits(state, disconnected);
    }
}

bool connect(const char *ssid, const char *password) {
    wifi_config_t config{};
    if (!ssid[0] || strlen(ssid) > sizeof(config.sta.ssid) ||
        strlen(password) > sizeof(config.sta.password)) return false;
    memcpy(config.sta.ssid, ssid, strlen(ssid));
    memcpy(config.sta.password, password, strlen(password));
    config.sta.threshold.authmode = password[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    stationConnected = false;
    xEventGroupClearBits(state, online | disconnected);
    if (esp_wifi_set_config(WIFI_IF_STA, &config) != ESP_OK) return false;
    const auto bits = pandacore::wifi_station::connect_once(
        {state, stationConnected, online, disconnected}, pdMS_TO_TICKS(20000));
    wifi_ap_record_t ap{};
    if ((bits & online) && esp_wifi_sta_get_ap_info(&ap) == ESP_OK &&
        !strcmp(reinterpret_cast<const char *>(ap.ssid), ssid)) return true;
    esp_wifi_disconnect();
    return false;
}

void reconnect(void *) {
    if (trial.ssid[0]) {
        if (connect(trial.ssid, trial.password) && saveWifi(trial.ssid, trial.password))
            ESP_LOGI("wifi", "New network verified");
        else ESP_LOGW("wifi", "Network change failed, restoring saved settings");
        trial = {};
        finishMaintenance();
        vTaskDelete(nullptr);
        return;
    }
    unsigned delay = 1;
    bool advertised = false;
    for (;;) {
        runtime::sample(runtime::Network);
        if (connect(settings.ssid, settings.password)) {
            delay = 1;
            if (!advertised && mdns_init() == ESP_OK) {
                esp_ip4_addr_t existing{};
                auto result = mdns_query_a("pandagarage", 1500, &existing);
                auto name = result == ESP_ERR_NOT_FOUND ? "pandagarage" : settings.name;
                if (mdns_hostname_set(name) == ESP_OK)
                    advertised = mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0) == ESP_OK;
            }
            runtime::sample(runtime::Network);
            xEventGroupWaitBits(state, disconnected, pdTRUE, pdFALSE, portMAX_DELAY);
        }
        vTaskDelay(pdMS_TO_TICKS(delay * 1000));
        if (delay < 32) delay *= 2;
    }
}
} // namespace

bool networkOnline() { return stationConnected; }

void loadNetworkRequest() {
    if (esp_reset_reason() == ESP_RST_SW && nextBoot.magic == requestMagic &&
        settings.configured && !busy()) {
        if (nextBoot.ssid[0]) {
            trial = nextBoot;
            trial.ssid[sizeof(trial.ssid) - 1] = 0;
            trial.password[sizeof(trial.password) - 1] = 0;
            claimMaintenance();
        } else {
            settings.configured = false;
            settings.recovery = true;
        }
    }
    nextBoot = {};
}

bool requestNetwork(const char *ssid, const char *password) {
    if (!claimMaintenance()) return false;
    nextBoot = {};
    if (ssid) {
        strlcpy(nextBoot.ssid, ssid, sizeof(nextBoot.ssid));
        strlcpy(nextBoot.password, password, sizeof(nextBoot.password));
    }
    nextBoot.magic = requestMagic;
    finishMaintenance();
    return true;
}

bool saveWifi(const char *ssid, const char *password) {
    Store wifi("wifi", true);
    return credentials::save(wifi, settings.ssid, settings.password, ssid, password);
}

bool testNetwork(const char *ssid, const char *password) {
    if (settings.configured) return false;
    if (networkOnline()) {
        if (esp_wifi_disconnect() != ESP_OK ||
            !(xEventGroupWaitBits(state, disconnected, pdTRUE, pdFALSE, pdMS_TO_TICKS(1000))
              & disconnected)) return false;
    }
    return connect(ssid, password);
}

void startNetwork(bool verifyOnly) {
    state = xEventGroupCreate();
    ESP_ERROR_CHECK(state ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    station = esp_netif_create_default_wifi_sta();
    const bool stationOnly = settings.configured || verifyOnly;
    auto *accessPoint = stationOnly ? nullptr : esp_netif_create_default_wifi_ap();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, onEvent, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, onEvent, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, onEvent, nullptr));
    ESP_ERROR_CHECK(esp_wifi_set_mode(stationOnly ? WIFI_MODE_STA : WIFI_MODE_APSTA));
    if (!stationOnly) {
        wifi_config_t ap{};
        strcpy(reinterpret_cast<char *>(ap.ap.ssid), "PandaGarage");
        ap.ap.max_connection = 2;
        if (*settings.repairKey) {
            strcpy(reinterpret_cast<char *>(ap.ap.password), settings.repairKey);
            ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
            ap.ap.max_connection = 1;
        }
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    }
    char hostname[33];
    strlcpy(hostname, settings.name, sizeof(hostname));
    if (esp_netif_set_hostname(station, hostname) != ESP_OK) ESP_LOGW("wifi", "Hostname unavailable");
    ESP_ERROR_CHECK(esp_wifi_start());
    if (verifyOnly) return;
    if (accessPoint) {
        if (xTaskCreatePinnedToCore(captiveDns, "setup-dns", 4096, accessPoint, 3, nullptr, 0) != pdPASS)
            ESP_LOGE("wifi", "Setup DNS unavailable, use the access point IP");
    } else {
        esp_wifi_set_ps(WIFI_PS_NONE);
        esp_sntp_config_t time = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
            3, ESP_SNTP_SERVER_LIST("pool.ntp.org", "time.google.com", "time.cloudflare.com"));
        esp_netif_sntp_init(&time);
        ESP_ERROR_CHECK(xTaskCreatePinnedToCore(reconnect, "network", 4096, nullptr, 4, nullptr, 0) == pdPASS
                        ? ESP_OK : ESP_ERR_NO_MEM);
    }
}
