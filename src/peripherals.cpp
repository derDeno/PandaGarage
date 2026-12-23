#include "app.h"
#include "policy.h"
#include "runtime.h"
#include <esp_task_wdt.h>
#include <bme280.h>
#include <algorithm>
#include <cmath>
#include <driver/i2c_master.h>
#include "buzzer.h"
#include <esp_log.h>
#include <esp_timer.h>
#include <string>

namespace {
struct Sample {
    float temperature = NAN, humidity = NAN, pressure = NAN, lux = NAN;
    float externalTemp = NAN, externalHumidity = NAN;
    float externalLux = NAN;
    int co2 = 0, external = 0, eco2 = 0, tvoc = 0, range = -1;
    bool fahrenheit = false, combine = false;
    int interval = 10000;
    int64_t climateAt = 0, lightAt = 0, externalAt = 0;
    uint32_t revision = 0;
};
Sample latest;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
TaskHandle_t buzzer;
using Device = i2c_master_dev_handle_t;

// Only the sensor task uses this bus. A missing device or a bad sample
// must not reset other devices. Reset at most once per sample pass.
bool busTimeout = false;
esp_err_t transfer(esp_err_t result) {
    using policy::Transfer;
    busTimeout |= policy::shouldResetBus(result == ESP_OK ? Transfer::Success :
                  result == ESP_ERR_TIMEOUT ? Transfer::BusTimeout : Transfer::MissingDevice);
    return result;
}

Device attach(i2c_master_bus_handle_t bus, uint8_t address) {
    const auto probe = i2c_master_probe(bus, address, 50);
    transfer(probe);
    if (probe != ESP_OK) return nullptr;
    i2c_device_config_t config{};
    config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    config.device_address = address;
    config.scl_speed_hz = 400000;
    Device device = nullptr;
    return i2c_master_bus_add_device(bus, &config, &device) == ESP_OK ? device : nullptr;
}

bool send(Device d, std::initializer_list<uint8_t> bytes) {
    return d && transfer(i2c_master_transmit(d, bytes.begin(), bytes.size(), 50)) == ESP_OK;
}

void waitMs(uint32_t duration) { vTaskDelay(pdMS_TO_TICKS(duration) + 1); }

bool initBme(Device device, bme280_dev &bme) {
    if (!device) return false;
    bme.intf = BME280_I2C_INTF;
    bme.intf_ptr = device;
    bme.delay_us = [](uint32_t us, void *) { waitMs((us + 999) / 1000); };
    bme.read = [](uint8_t reg, uint8_t *data, uint32_t size, void *ctx) -> int8_t {
        return transfer(i2c_master_transmit_receive(static_cast<Device>(ctx), &reg, 1, data, size, 50)) == ESP_OK ? 0 : -1;
    };
    bme.write = [](uint8_t reg, const uint8_t *data, uint32_t size, void *ctx) -> int8_t {
        uint8_t bytes[32] = {reg};
        if (size >= sizeof(bytes)) return -1;
        memcpy(bytes + 1, data, size);
        return transfer(i2c_master_transmit(static_cast<Device>(ctx), bytes, size + 1, 50)) == ESP_OK ? 0 : -1;
    };
    bme280_settings config{};
    config.osr_p = config.osr_t = config.osr_h = BME280_OVERSAMPLING_2X;
    return bme280_init(&bme) == BME280_OK &&
           bme280_set_sensor_settings(BME280_SEL_ALL_SETTINGS, &config, &bme) == BME280_OK;
}

bool scdRead(Device d, std::initializer_list<uint8_t> command, uint16_t *words, size_t count) {
    uint8_t bytes[9];
    if (count > 3 || !send(d, command)) return false;
    waitMs(2);
    if (transfer(i2c_master_receive(d, bytes, 3 * count, 50)) != ESP_OK) return false;
    for (size_t i = 0; i < count; ++i) {
        auto p = bytes + 3 * i;
        uint8_t crc = 0xff;
        for (int j = 0; j < 2; ++j) {
            crc ^= p[j];
            for (int bit = 0; bit < 8; ++bit)
                crc = (crc << 1) ^ ((crc & 0x80) ? 0x31 : 0);
        }
        if (crc != p[2]) return false;
        words[i] = (p[0] << 8) | p[1];
    }
    return true;
}

bool readRegister(Device dev, uint8_t reg, uint8_t *out, size_t count) {
    return dev && transfer(i2c_master_transmit_receive(dev, &reg, 1, out, count, 50)) == ESP_OK;
}

bool readVl(Device dev, uint16_t reg, uint8_t *out, size_t count = 1) {
    uint8_t address[] = {uint8_t(reg >> 8), uint8_t(reg)};
    return dev && transfer(i2c_master_transmit_receive(dev, address, 2, out, count, 50)) == ESP_OK;
}

bool initVl(Device dev) {
    uint8_t id;
    if (!readVl(dev, 0, &id) || id != 0xb4) return false;
    // VL6180X startup tuning and single-shot interrupt configuration.
    constexpr struct { uint16_t reg; uint8_t value; } init[] = {
        {0x207,1},{0x208,1},{0x96,0},{0x97,0xfd},{0xe3,0},{0xe4,4},{0xe5,2},
        {0xe6,1},{0xe7,3},{0xf5,2},{0xd9,5},{0xdb,0xce},{0xdc,3},{0xdd,0xf8},
        {0x9f,0},{0xa3,0x3c},{0xb7,0},{0xbb,0x3c},{0xb2,9},{0xca,9},{0x198,1},
        {0x1b0,0x17},{0x1ad,0},{0xff,5},{0x100,5},{0x199,5},{0x1a6,0x1b},
        {0x1ac,0x3e},{0x1a7,0x1f},{0x30,0},{0x11,0x10},{0x10a,0x30},{0x3f,0x42},
        {0x31,0xff},{0x40,0},{0x41,100},{0x2e,1},{0x14,0x24},{0x16,0},{0x15,7}
    };
    for (auto item : init)
        if (!send(dev, {uint8_t(item.reg >> 8), uint8_t(item.reg), item.value})) return false;
    return true;
}

bool waitVl(Device dev, uint8_t mask, uint8_t ready) {
    for (int attempt = 0; attempt < 30; ++attempt) {
        uint8_t status;
        if (!readVl(dev, 0x4f, &status)) return false;
        if ((status & mask) == ready) return true;
        waitMs(5);
    }
    return false;
}

enum class Result { Good, Waiting, Failed };

Result readExternal(Device ext, Sample &s) {
    if (s.external == 1) {
        uint8_t data[6];
        s.externalTemp = s.externalHumidity = NAN;
        if (transfer(i2c_master_receive(ext, data, sizeof(data), 50)) != ESP_OK || (data[0] & 0x88) != 8) return Result::Failed;
        s.externalHumidity = ((data[1] << 12) | (data[2] << 4) | (data[3] >> 4)) * (100.f / 1048576);
        s.externalTemp = (((data[3] & 15) << 16) | (data[4] << 8) | data[5]) * (200.f / 1048576) - 50;
    } else if (s.external == 2 || s.external == 3) {
        uint16_t words[3];
        bool valid = scdRead(ext, {0xe4, 0xb8}, words, 1);
        if (valid && !(words[0] & 0x7ff)) return Result::Waiting;
        if (!valid || !scdRead(ext, {0xec, 0x05}, words, 3) || !words[0] || words[0] > 8000) {
            s.co2 = 0;
            s.externalTemp = s.externalHumidity = NAN;
            return Result::Failed;
        }
        s.co2 = words[0];
        s.externalTemp = -45 + 175.f * words[1] / 65535;
        s.externalHumidity = 100.f * words[2] / 65535;
    } else if (s.external == 4) {
        uint8_t data[8];
        bool valid = readRegister(ext, 0, data, 1) && !(data[0] & 1);
        if (valid && !(data[0] & 8)) return Result::Waiting;
        s.externalTemp = NAN;
        s.eco2 = 0;
        if (!valid || !readRegister(ext, 2, data, 8) || (data[4] & 1)) return Result::Failed;
        s.eco2 = (data[0] << 8) | data[1];
        s.tvoc = (data[2] << 8) | data[3];
        if (!readRegister(ext, 6, data, 4)) return Result::Good;
        int ref = (data[0] << 8) | data[1], ntc = (data[2] << 8) | data[3];
        if (!ref || !ntc) return Result::Good;
        const float temp = 1.f / (logf(float(ntc) / ref) / 3380 + 1.f / 298.15f) - 273.15f;
        static const float offset = temp - 25;
        s.externalTemp = temp - offset;
    } else if (s.external == 5) {
        uint8_t value[2], status;
        s.externalLux = NAN;
        s.range = -1;
        if (waitVl(ext, 0x38, 0x20) && readVl(ext, 0x50, value, 2))
            s.externalLux = ((value[0] << 8) | value[1]) * 0.064f;
        send(ext, {0, 0x15, 7});
        if (send(ext, {0, 0x18, 1}) && waitVl(ext, 7, 4) && readVl(ext, 0x4d, &status) &&
            !(status >> 4) && readVl(ext, 0x62, value)) s.range = value[0];
        send(ext, {0, 0x15, 7});
    }
    if (s.external == 5 && !std::isfinite(s.externalLux) && s.range < 0) return Result::Failed;
    return Result::Good;
}

bool initExternal(Device ext, int type) {
    if (!ext) return false;
    if (type == 1) {
        if (!send(ext, {0xe1, 8, 0})) return false;
        waitMs(20);
    } else if (type == 2 || type == 3) {
        send(ext, {0x3f, 0x86});
        waitMs(500);
        return send(ext, {0x21, 0xb1});
    } else if (type == 4) {
        uint8_t id;
        if (!readRegister(ext, 0x20, &id, 1) || id != 0x81 ||
            !send(ext, {0xff, 0x11, 0xe5, 0x72, 0x8a})) return false;
        waitMs(100);
        if (!send(ext, {0xf4})) return false;
        waitMs(100);
        return send(ext, {1, 0x10});
    } else if (type == 5) return initVl(ext);
    return true;
}

struct Slot {
    Device device = nullptr;
    policy::Backoff retry;
    int64_t next = 0, attached = 0;
    void finish(Result result, int64_t &sampled, int interval) {
        const auto now = esp_timer_get_time();
        if (result == Result::Waiting &&
            !policy::stale(now, sampled ? sampled : attached, sampled ? interval : 5000)) {
            next = now + std::min(interval, 1000) * 1000LL;
            return;
        }
        if (result == Result::Good) {
            retry.reset();
            sampled = now;
            return;
        }
        sampled = 0;
        if (device) {
            i2c_master_bus_rm_device(device);
            device = nullptr;
        }
        retry.failed(now);
        next = retry.due;
    }
};

// Keep raw readings separate. Recompute combined values after filtering expired sources.
Sample snapshot() {
    portENTER_CRITICAL(&lock);
    Sample s = latest;
    portEXIT_CRITICAL(&lock);
    const auto now = esp_timer_get_time();
    if (!s.climateAt || policy::stale(now, s.climateAt, s.interval)) {
        s.climateAt = 0;
        s.temperature = s.humidity = s.pressure = NAN;
    }
    if (!s.lightAt || policy::stale(now, s.lightAt, s.interval)) {
        s.lightAt = 0;
        s.lux = NAN;
    }
    if (!s.externalAt || policy::stale(now, s.externalAt, s.interval)) {
        s.externalAt = 0;
        s.co2 = s.eco2 = s.tvoc = 0;
        s.externalTemp = s.externalHumidity = s.externalLux = NAN;
        s.range = -1;
    }
    if (s.combine) {
        auto combine = [](float &value, float extra) {
            if (std::isfinite(extra)) value = std::isfinite(value) ? (value + extra) / 2 : extra;
        };
        combine(s.temperature, s.externalTemp);
        combine(s.humidity, s.externalHumidity);
        combine(s.lux, s.externalLux);
    }
    if (s.fahrenheit) s.temperature = s.temperature * 1.8f + 32;
    return s;
}

void sampleTask(void *) {
    i2c_master_bus_config_t config{};
    config.i2c_port = I2C_NUM_0;
    config.sda_io_num = GPIO_NUM_11;
    config.scl_io_num = GPIO_NUM_12;
    config.clk_source = I2C_CLK_SRC_DEFAULT;
    config.glitch_ignore_cnt = 7;
    config.flags.enable_internal_pullup = true;
    Sample s;
    s.interval = settings.interval;
    s.external = settings.external;
    s.fahrenheit = settings.tempUnit;
    s.combine = settings.combine;
    const int externalPeriod = policy::sensorPeriod(s.external, s.interval);
    i2c_master_bus_handle_t bus = nullptr;
    policy::Backoff busRetry;
    Slot light, climate, ext;
    bme280_dev bme{};
    waitMs(200);
    ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));
    for (;;) {
        esp_task_wdt_reset();
        runtime::sample(runtime::Sensor);
        const auto now = esp_timer_get_time();
        const auto next = bus ? std::min({light.next, climate.next, s.external ? ext.next : INT64_MAX})
                              : busRetry.due;
        if (now < next) {
            waitMs(std::min<int64_t>((next - now) / 1000, 5000));
            continue;
        }
        if (!bus && i2c_new_master_bus(&config, &bus) != ESP_OK) {
            bus = nullptr;
            busRetry.failed(now);
            continue;
        }
        const bool l = now >= light.next, c = now >= climate.next, e = s.external && now >= ext.next;
        const auto deadline = now + s.interval * 1000LL;
        if (l) light.next = deadline;
        if (c) climate.next = deadline;
        if (e) ext.next = now + externalPeriod * 1000LL;
        bool warming = false;
        if (l && !light.device) light.device = attach(bus, 0x23);
        bool ready = true;
        if (c && !climate.device) {
            climate.device = attach(bus, 0x76);
            bme = {};
            ready = initBme(climate.device, bme);
        }
        bool externalReady = true;
        if (e && !ext.device) {
            constexpr uint8_t addresses[] = {0, 0x38, 0x62, 0x62, 0x5a, 0x29};
            ext.device = attach(bus, addresses[s.external]);
            if (s.external == 5 && !ext.device) ext.device = attach(bus, 0x30);
            externalReady = initExternal(ext.device, s.external);
            ext.attached = esp_timer_get_time();
            warming = externalReady && s.external >= 2 && s.external <= 4;
            if (warming) ext.next = ext.attached + policy::sensorPeriod(s.external, 0) * 1000LL;
        }
        const bool lux = l && send(light.device, {0x20});
        const bool measuring = c && ready &&
            bme280_set_sensor_mode(BME280_POWERMODE_FORCED, &bme) == BME280_OK;
        if (e && externalReady && s.external == 1) externalReady = send(ext.device, {0xac, 0x33, 0});
        if (e && externalReady && s.external == 5) externalReady = send(ext.device, {0, 0x38, 1});
        if (lux || measuring || (e && externalReady && (s.external == 1 || s.external == 5))) waitMs(185);
        if (l) {
            uint8_t bytes[2];
            bool ok = lux && transfer(i2c_master_receive(light.device, bytes, 2, 50)) == ESP_OK;
            if (ok) s.lux = ((bytes[0] << 8) | bytes[1]) / 1.2f;
            light.finish(ok ? Result::Good : Result::Failed, s.lightAt, s.interval);
        }
        if (c) {
            bme280_data data{};
            bool ok = measuring && bme280_get_sensor_data(BME280_ALL, &data, &bme) == BME280_OK;
            if (ok) {
                s.temperature = data.temperature;
                s.humidity = data.humidity;
                s.pressure = data.pressure / 100;
            }
            climate.finish(ok ? Result::Good : Result::Failed, s.climateAt, s.interval);
        }
        if (e && !warming) ext.finish(externalReady ? readExternal(ext.device, s) : Result::Failed,
                          s.externalAt, externalPeriod);
        if (busTimeout) {
            ++runtime::busResets;
            busTimeout = false;
            i2c_master_bus_reset(bus);
        }
        ++s.revision;
        portENTER_CRITICAL(&lock);
        latest = s;
        portEXIT_CRITICAL(&lock);
        sendEvents(true);
    }
}

using tones::Note;
constexpr Note beep[] = {{880,250},{880,250}};
constexpr Note alarm[] = {{880,150},{698,150},{523,300}};
constexpr Note melody[] = {
    {659,150},{698,150},{784,300},{0,100},{784,150},{880,150},{988,300},{0,100},
    {988,150},{1046,150},{1175,300},{0,100},{1318,150},{1175,150},{1046,300},{0,100},
    {988,150},{784,150},{880,300},{0,100},{659,400},{784,200},{523,600}
};

template<size_t N> void play(const Note (&notes)[N]) {
    auto result = tones::play(notes, waitMs);
    if (result != ESP_OK) ESP_LOGE("buzzer", "Playback failed: %s", esp_err_to_name(result));
}

void buzzerTask(void *) {
    Store db("deviceSettings");
    bool enabled = db.byte("buzzerSet");
    bool opening = db.byte("buzzerOpening"), closing = db.byte("buzzerClosing");
    int tune = db.integer("buzzerTune", 0);
    if (enabled) play(tones::startup);
    for (;;) {
        runtime::sample(runtime::Buzzer);
        uint32_t requested = 0;
        if (!xTaskNotifyWait(0, UINT32_MAX, &requested, enabled ? pdMS_TO_TICKS(100) : portMAX_DELAY)) {
            const auto door = PandaHCP::state();
            const bool closingMotion = door.state == PandaHCP::DoorState::CLOSING ||
                (door.state != PandaHCP::DoorState::OPENING && door.targetPosition < door.currentPosition);
            if (door.hint != HcpHint::Unknown && door.moving() &&
                (closingMotion ? closing : opening)) requested = tune;
        }
        if (requested == 1) play(beep);
        if (requested == 2) play(alarm);
        if (requested == 3) play(melody);
    }
}
} // namespace

void publishSensorSnapshot(bool first) {
    static uint32_t revision = 0;
    static int64_t nextCheck = 0;
    const auto &thresholds = settings.thresholds;
    const auto now = esp_timer_get_time();
    Sample s = snapshot();
    if (!first && s.revision == revision && now < nextCheck) return;
    bool ok = publishSensor("temp", s.temperature, first, thresholds[0]);
    ok &= publishSensor("humidity", s.humidity, first, thresholds[1]);
    ok &= publishSensor("pressure", s.pressure, first, thresholds[2]);
    ok &= publishSensor("lux", s.lux, first, thresholds[3]);
    if (s.external == 2 || s.external == 3)
        ok &= publishSensor("co2", s.co2 ? s.co2 : NAN, first);
    if (s.external == 4) {
        ok &= publishSensor("eco2", s.eco2 ? s.eco2 : NAN, first);
        ok &= publishSensor("tvoc", s.eco2 ? s.tvoc : NAN, first);
    }
    revision = s.revision;
    nextCheck = now + (ok ? policy::second : 250000);
}

void describeSensors(JsonObject out) {
    Sample s = snapshot();
    out["available"]["climate"] = s.climateAt != 0;
    out["available"]["light"] = s.lightAt != 0;
    if (s.external) out["available"]["external"] = s.externalAt != 0;
    out["temperature"] = s.temperature;
    out["humidity"] = s.humidity;
    out["pressure"] = s.pressure;
    out["lux"] = s.lux;
    out["tempUnit"] = int(s.fahrenheit);
    out["combineSensors"] = s.combine;
    if (s.external) {
        out["externalSensor"] = s.external;
        JsonDocument extra;
        extra.to<JsonObject>();
        if (std::isfinite(s.externalTemp)) {
            extra["temperature"] = policy::externalTemperature(s.external, s.fahrenheit, s.externalTemp);
            if (std::isfinite(s.externalHumidity)) extra["humidity"] = s.externalHumidity;
            if (s.co2) extra["co2"] = s.co2;
        }
        if (s.eco2) {
            extra["eco2"] = s.eco2;
            extra["tvoc"] = s.tvoc;
        }
        if (std::isfinite(s.externalLux)) extra["lux"] = s.externalLux;
        if (s.range >= 0) extra["range"] = s.range;
        std::string text;
        serializeJson(extra, text);
        out["extSensorData"] = text;
    } else out["externalSensor"] = "none";
}

bool playTune(int tune) {
    return buzzer && tune >= 0 && tune <= 3 &&
           xTaskNotify(buzzer, tune, eSetValueWithOverwrite) == pdPASS;
}

void startPeripherals() {
    portENTER_CRITICAL(&lock);
    latest.external = settings.external;
    latest.fahrenheit = settings.tempUnit;
    latest.combine = settings.combine;
    portEXIT_CRITICAL(&lock);
    if (xTaskCreatePinnedToCore(sampleTask, "sensors", 5120, nullptr, 2, nullptr, 1) != pdPASS)
        ESP_LOGE("sensors", "Task allocation failed");
    ledc_timer_config_t timer{};
    timer.speed_mode = LEDC_LOW_SPEED_MODE;
    timer.duty_resolution = LEDC_TIMER_8_BIT;
    timer.timer_num = LEDC_TIMER_0;
    timer.freq_hz = 880;
    timer.clk_cfg = LEDC_AUTO_CLK;
    ledc_channel_config_t channel{};
    channel.gpio_num = 3;
    channel.speed_mode = LEDC_LOW_SPEED_MODE;
    channel.channel = LEDC_CHANNEL_0;
    channel.timer_sel = LEDC_TIMER_0;
    if (ledc_timer_config(&timer) != ESP_OK || ledc_channel_config(&channel) != ESP_OK ||
        xTaskCreatePinnedToCore(buzzerTask, "buzzer", 3072, nullptr, 2, &buzzer, 1) != pdPASS)
        ESP_LOGE("buzzer", "Buzzer initialization failed");
}
