#pragma once

#include <driver/uart.h>
#include <esp_timer.h>
#include "hcp_frame.h"
#include "hcp_history.h"

// UART2 and its event queue belong exclusively to the bus task.
class HcpPort {
    static constexpr auto uart = UART_NUM_2;
    QueueHandle_t events = nullptr;
    volatile uint32_t lastEdge = 0;
    uint32_t edge = 0;
    static void IRAM_ATTR falling(void *ctx) {
        static_cast<HcpPort *>(ctx)->lastEdge = esp_timer_get_time();
    }

    void discard() {
        xQueueReset(events);
        uart_flush_input(uart);
        size = 0;
    }

   public:
    uint8_t bytes[256];
    size_t size = 0;
    bool error = false;

    bool begin() {
        digitalWrite(RS_EN, LOW);
        if (events) {
            detachInterrupt(RS_RXD);
            uart_driver_delete(uart);
            events = nullptr;
        }
        lastEdge = 0;
        size = 0;
        uart_config_t config = {};
        config.baud_rate = 57600;
        config.data_bits = UART_DATA_8_BITS;
        config.parity = UART_PARITY_EVEN;
        config.stop_bits = UART_STOP_BITS_1;
        config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
        config.source_clk = UART_SCLK_APB;
        if (uart_param_config(uart, &config) != ESP_OK ||
            uart_set_pin(uart, RS_TXD, RS_RXD, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK ||
            uart_driver_install(uart, 1024, 0, 24, &events, 0) != ESP_OK) return false;
        // Four silent characters delimit RTU frames. Interrupt only timestamps
        // the edge; all parsing, allocation and transmission stay in task context.
        if (uart_set_rx_timeout(uart, 4) != ESP_OK) {
            uart_driver_delete(uart);
            events = nullptr;
            return false;
        }
        attachInterruptArg(RS_RXD, falling, this, FALLING);
        return true;
    }

    HcpFrame::Result receive(uint8_t address) {
        using HcpFrame::Result;
        error = false;
        if (!events) {
            vTaskDelay(pdMS_TO_TICKS(20));
            return Result::Idle;
        }
        uart_event_t event;
        if (!xQueueReceive(events, &event, pdMS_TO_TICKS(10))) {
            if (!size) return Result::Idle;
            discard();
            return Result::Malformed;
        }
        if (event.type != UART_DATA || !event.size || event.size > sizeof(bytes) - size ||
            uart_read_bytes(uart, bytes + size, event.size, 0) != (int)event.size) {
            error = true;
            discard();
            return Result::Malformed;
        }
        size += event.size;
        if (!event.timeout_flag) return Result::Idle;
        edge = lastEdge;
        receivedAt = esp_timer_get_time();
        const auto result = HcpFrame::classify(bytes, size, address);
        tail = hcpTailUs(bytes[size - 1]);
        size = 0;
        return result;
    }

    // Do not transmit into a newer telegram. Also reject an old request after
    // a task stall. No late press should be played back into a later poll.
    bool available(uint32_t &elapsed) const {
        const uint32_t since = uint32_t(esp_timer_get_time()) - edge;
        // A missing GPIO interrupt must not disable the UART. In that case
        // use event dispatch plus four 8E1 character times as a lower bound.
        elapsed = edge ? (since > tail ? since - tail : 0)
                       : uint32_t(esp_timer_get_time()) - receivedAt + 764;
        return edge == lastEdge && !uxQueueMessagesWaiting(events) && digitalRead(RS_RXD);
    }

    bool send(const uint8_t *data, size_t length) {
        digitalWrite(RS_EN, HIGH);
        const int sent = uart_write_bytes(uart, data, length);
        const auto result = uart_wait_tx_done(uart, pdMS_TO_TICKS(10));
        digitalWrite(RS_EN, LOW);
        return sent == (int)length && result == ESP_OK;
    }

   private:
    uint32_t tail = 0, receivedAt = 0;
};
