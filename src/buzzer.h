#pragma once
#include <cstddef>
#include <cstdint>
#ifdef ESP_PLATFORM
#include <driver/ledc.h>
#endif

namespace tones {
struct Note { uint16_t hz, ms; };
constexpr Note startup[] = {{523,200},{659,200},{783,200},{1046,400}};

// Only the buzzer task drives this channel. Separate duty and update calls
// avoid the fade service required by ledc_set_duty_and_update in IDF 6.1.
template<size_t N>
esp_err_t play(const Note (&notes)[N], void (*waitMs)(uint32_t)) {
    constexpr auto mode = LEDC_LOW_SPEED_MODE;
    constexpr auto channel = LEDC_CHANNEL_0;
    for (auto note : notes) {
        if (note.hz) {
            auto result = ledc_set_freq(mode, LEDC_TIMER_0, note.hz);
            if (result == ESP_OK) result = ledc_set_duty(mode, channel, 128);
            if (result == ESP_OK) result = ledc_update_duty(mode, channel);
            if (result == ESP_OK) waitMs(note.ms);
            // Stop even on error. The next update re-enables the output.
            auto stopped = ledc_stop(mode, channel, 0);
            if (result != ESP_OK) return result;
            if (stopped != ESP_OK) return stopped;
        } else {
            waitMs(note.ms);
        }
        waitMs(50);
    }
    return ESP_OK;
}
} // namespace tones
