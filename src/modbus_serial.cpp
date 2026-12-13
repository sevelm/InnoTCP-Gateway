#include "modbus_transport.hpp"

#include <driver/uart.h>
#include <driver/gpio.h>
#include <driver/pcnt.h>
#include <esp_rom_gpio.h>
#include <hal/gpio_ll.h>
#include <soc/gpio_sig_map.h>
#include <esp_timer.h>
#include <string.h>

#include "hardware_profile.hpp"

namespace Modbus {
namespace {
constexpr uart_port_t port = UART_NUM_2;
uint32_t silence;
uint32_t frameGap;
int64_t lastActivity;
uint8_t rx[maxRtu + 1];
size_t used;
size_t echo;
bool counters = false;

// Observe falling edges independently of the UART decoder. The input matrix
// can sample the output pad without changing its UART function or driving RX.
bool watchPin(int pin, pcnt_unit_t unit, int signal) {
    pcnt_config_t cfg{};
    cfg.pulse_gpio_num = PCNT_PIN_NOT_USED;
    cfg.ctrl_gpio_num = PCNT_PIN_NOT_USED;
    cfg.unit = unit;
    cfg.channel = PCNT_CHANNEL_0;
    cfg.lctrl_mode = cfg.hctrl_mode = PCNT_MODE_KEEP;
    cfg.pos_mode = PCNT_COUNT_DIS;
    cfg.neg_mode = PCNT_COUNT_INC;
    cfg.counter_h_lim = 32767;
    cfg.counter_l_lim = -1;
    if (pcnt_unit_config(&cfg) != ESP_OK) return false;
    gpio_ll_input_enable(&GPIO, gpio_num_t(pin));
    esp_rom_gpio_connect_in_signal(pin, signal, false);
    return pcnt_counter_clear(unit) == ESP_OK && pcnt_counter_resume(unit) == ESP_OK;
}

void discardInput() {
    uart_flush_input(port);
    used = 0;
    echo = 0;
}

// A read may return only part of an RTU frame. Wait for a silent interval
// before validating the CRC, so a valid prefix cannot hide trailing bytes.
enum class Read { Pending, Broken, Ready };
Read pollSerial(Frame &frame) {
    // Drop only bytes known to have arrived before TX completed. Flushing
    // the entire RX FIFO after a write can lose a fast slave's first bytes.
    if (echo) {
        const int n = uart_read_bytes(port, rx, echo < sizeof(rx) ? echo : sizeof(rx), 0);
        if (n <= 0) return Read::Pending;
        echo -= n;
        if (echo) return Read::Pending;
    }
    size_t available = 0;
    if (uart_get_buffered_data_len(port, &available) != ESP_OK) return Read::Broken;
    const size_t space = sizeof(rx) - used;
    const int n = available ? uart_read_bytes(port, rx + used, available < space ? available : space, 0) : 0;
    if (n > 0) {
        serialTraffic(0, n, false);
        lastActivity = esp_timer_get_time();
        used += n;
        if (used > maxRtu) {
            discardInput();
            return Read::Broken;
        }
    }
    if (!used || esp_timer_get_time() - lastActivity < silence) return Read::Pending;
    const size_t count = used;
    used = 0;
    return decodeRtu(rx, count, frame) ? Read::Ready : Read::Broken;
}

bool transmit(const Frame &f) {
    uint8_t bytes[maxRtu];
    const size_t len = encodeRtu(f, bytes);
    if (!len) return false;
    const bool automatic = settings().stop == 0;
    if (automatic && uart_set_stop_bits(port, UART_STOP_BITS_2) != ESP_OK) return false;
    // A low idle level can indicate swapped A/B. It is not proof of polarity.
    const bool idleLow = gpio_get_level(gpio_num_t(Hardware::rs485Rx)) == 0;
    const int sent = uart_write_bytes(port, bytes, len);
    const uint32_t txLimit = 100 + (len * 12000UL) / settings().baud;
    const bool ok = uart_wait_tx_done(port, pdMS_TO_TICKS(txLimit)) == ESP_OK;
    lastActivity = esp_timer_get_time();
    echo = 0;
    uart_get_buffered_data_len(port, &echo);
    if (sent > 0) serialTraffic(sent, 0, idleLow);
    if (automatic && uart_set_stop_bits(port, UART_STOP_BITS_1) != ESP_OK) return false;
    return ok && sent == int(len);
}
} // namespace

bool openSerial(const Settings &s) {
    uart_config_t cfg{};
    cfg.baud_rate = s.baud;
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = s.parity == 'N' ? UART_PARITY_DISABLE :
                 s.parity == 'E' ? UART_PARITY_EVEN : UART_PARITY_ODD;
    cfg.stop_bits = s.stop == 2 ? UART_STOP_BITS_2 : UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    cfg.source_clk = UART_SCLK_APB;
    Settings base = s;
    base.delay = 0;
    silence = s.baud > 19200 ? 1750 : gapUs(base);
    frameGap = gapUs(s);
    lastActivity = esp_timer_get_time();
    const bool ready = uart_driver_install(port, 1024, 0, 0, nullptr, 0) == ESP_OK &&
           uart_param_config(port, &cfg) == ESP_OK &&
           uart_set_pin(port, Hardware::rs485Tx, Hardware::rs485Rx,
                        UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) == ESP_OK &&
           uart_set_rx_full_threshold(port, s.baud <= 19200 ? 1 : 4) == ESP_OK &&
           uart_set_rx_timeout(port, 1) == ESP_OK;
    counters = ready && !s.inverse &&
               watchPin(Hardware::rs485Tx, PCNT_UNIT_0, PCNT_SIG_CH0_IN0_IDX) &&
               watchPin(Hardware::rs485Rx, PCNT_UNIT_1, PCNT_SIG_CH0_IN1_IDX);
    return ready;
}

bool serialEdges(int16_t &tx, int16_t &rx) {
    return counters && pcnt_get_counter_value(PCNT_UNIT_0, &tx) == ESP_OK &&
           pcnt_get_counter_value(PCNT_UNIT_1, &rx) == ESP_OK;
}

bool receiveSerial(Frame &q) {
    const Read r = pollSerial(q);
    if (r == Read::Broken) countBadFrame();
    return r == Read::Ready;
}

bool sendSerial(const Frame &f) {
    while (esp_timer_get_time() - lastActivity < silence) vTaskDelay(1);
    return transmit(f);
}

Outcome exchangeSerial(const Frame &q, Frame &response) {
    // Drain late responses before starting another transaction. Never resend
    // a write after a timeout, even if its acknowledgement was lost.
    const int64_t limit = esp_timer_get_time() + frameGap + 500000;
    for (;;) {
        size_t pending = 0;
        if (uart_get_buffered_data_len(port, &pending) != ESP_OK) return Outcome::Unavailable;
        if (pending) {
            discardInput();
            lastActivity = esp_timer_get_time();
        }
        if (esp_timer_get_time() - lastActivity >= frameGap) break;
        if (esp_timer_get_time() > limit) return Outcome::Unavailable;
        vTaskDelay(1);
    }
    const int64_t deadline = esp_timer_get_time() + int64_t(settings().timeout) * 1000;
    if (counters) {
        pcnt_counter_clear(PCNT_UNIT_0);
        pcnt_counter_clear(PCNT_UNIT_1);
    }
    if (!transmit(q)) return Outcome::Unavailable;
    Outcome result = Outcome::Timeout;
    Frame candidate;
    while (esp_timer_get_time() < deadline || (used && lastActivity <= deadline)) {
        const Read r = pollSerial(candidate);
        if (r == Read::Broken) {
            countBadFrame();
            result = Outcome::Crc;
        } else if (r == Read::Ready && lastActivity <= deadline) {
            if (matches(q, candidate)) {
                response = candidate;
                response.tx = q.tx;
                return Outcome::Success;
            }
            result = Outcome::Invalid;
        }
        vTaskDelay(1);
    }
    if (used) {
        countBadFrame();
        discardInput();
        result = Outcome::Crc;
    }
    lastActivity = esp_timer_get_time();
    return result;
}

} // namespace Modbus
