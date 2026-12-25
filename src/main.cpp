#include "rg_core.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "driver/gpio.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "driver/usb_serial_jtag.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"

#ifndef RG_LED_GPIO
#define RG_LED_GPIO 27
#endif

#ifndef RG_BTN_GPIO
#define RG_BTN_GPIO 28
#endif

#ifndef RG_HAS_5GHZ
#define RG_HAS_5GHZ 1
#endif

#ifndef RG_BOARD_NAME
#define RG_BOARD_NAME "waveshare_esp32c5"
#endif

static constexpr const char* kTag = "roomguard";
static constexpr size_t kCaptureSnapLen = 96;
static constexpr size_t kRxQueueDepth = 64;

static constexpr uint8_t kChannels24G[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
#if RG_HAS_5GHZ
static constexpr uint8_t kChannels5G[] = {36, 40, 44, 48, 52, 56, 60, 64, 149, 153, 157, 161, 165};
#endif

enum class EventKind : uint8_t {
    Wifi = 0,
    Ble = 1,
};

struct RxEvent {
    EventKind kind;
    rg::Band band;
    uint8_t channel;
    int8_t rssi;
    uint16_t cap_len;
    uint32_t sig_len;
    uint32_t ts_ms;
    uint8_t mac[6];
    uint8_t data[kCaptureSnapLen];
};

// Shared state
static rg::RadarEngine g_engine;
static SemaphoreHandle_t g_engine_mtx = nullptr;
static QueueHandle_t g_rx_queue = nullptr;

static std::atomic<bool> g_ble_synced{false};
static std::atomic<uint8_t> g_ble_addr_type{BLE_OWN_ADDR_PUBLIC};
static std::atomic<bool> g_ble_active{false};
static std::atomic<uint8_t> g_cur_band{static_cast<uint8_t>(rg::Band::Wifi24G)};
static std::atomic<uint8_t> g_cur_channel{1};
static std::atomic<bool> g_paused{false};
static std::atomic<uint32_t> g_trust_flash_until_ms{0};
static std::atomic<uint32_t> g_dropped_events{0};
static std::atomic<uint8_t> g_led_mode{static_cast<uint8_t>(rg::LedMode::ScanCyan)};
static std::atomic<uint8_t> g_led_prox{0};
static std::atomic<bool> g_btn_short_pending{false};
static std::atomic<bool> g_btn_long_pending{false};
static std::atomic<uint32_t> g_lock_update_seq{0};

static inline uint32_t now_ms() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
}

// ---------- WS2812B RGB Driver on GPIO27 (RMT) ----------
struct Ws2812 {
    rmt_channel_handle_t chan = nullptr;
    rmt_encoder_handle_t enc = nullptr;
    rmt_symbol_word_t symbols[25];

    void init(int gpio) {
        rmt_tx_channel_config_t tx_cfg = {};
        tx_cfg.gpio_num = static_cast<gpio_num_t>(gpio);
        tx_cfg.clk_src = RMT_CLK_SRC_DEFAULT;
        tx_cfg.resolution_hz = 10 * 1000 * 1000;  // 100 ns per tick
        tx_cfg.mem_block_symbols = 64;
        tx_cfg.trans_queue_depth = 2;
        if (rmt_new_tx_channel(&tx_cfg, &chan) != ESP_OK) {
            chan = nullptr;
            return;
        }
        rmt_copy_encoder_config_t copy_cfg = {};
        if (rmt_new_copy_encoder(&copy_cfg, &enc) != ESP_OK) {
            enc = nullptr;
            return;
        }
        if (rmt_enable(chan) != ESP_OK) {
            chan = nullptr;
        }
    }

    void show(uint8_t r, uint8_t g, uint8_t b) {
        if (!chan || !enc) return;
        // Standard WS2812B GRB wire order
        const uint32_t grb = (static_cast<uint32_t>(g) << 16) |
                             (static_cast<uint32_t>(r) << 8) |
                             static_cast<uint32_t>(b);
        for (int i = 0; i < 24; ++i) {
            const bool bit = ((grb >> (23 - i)) & 1u) != 0;
            rmt_symbol_word_t w = {};
            if (bit) {
                w.duration0 = 9;  // 900 ns high
                w.level0 = 1;
                w.duration1 = 3;  // 300 ns low
                w.level1 = 0;
            } else {
                w.duration0 = 3;  // 300 ns high
                w.level0 = 1;
                w.duration1 = 9;  // 900 ns low
                w.level1 = 0;
            }
            symbols[i] = w;
        }
        rmt_symbol_word_t rst = {};
        rst.duration0 = 400;  // 80 us reset low
        rst.level0 = 0;
        rst.duration1 = 400;
        rst.level1 = 0;
        symbols[24] = rst;

        rmt_transmit_config_t tcfg = {};
        tcfg.loop_count = 0;
        if (rmt_transmit(chan, enc, symbols, sizeof(symbols), &tcfg) == ESP_OK) {
            rmt_tx_wait_all_done(chan, pdMS_TO_TICKS(20));
        }
    }
};

static Ws2812 g_led;

static void led_task(void*) {
    // Brief boot self-test so user immediately sees RGB working on GPIO27.
    g_led.show(28, 0, 0);
    vTaskDelay(pdMS_TO_TICKS(150));
    g_led.show(0, 28, 0);
    vTaskDelay(pdMS_TO_TICKS(150));
    g_led.show(0, 0, 28);
    vTaskDelay(pdMS_TO_TICKS(150));
    g_led.show(0, 22, 26);
    vTaskDelay(pdMS_TO_TICKS(150));

    while (true) {
        const uint32_t t = now_ms();
        if (t < g_trust_flash_until_ms.load()) {
            const bool on = ((t / 90u) % 2u) == 0;
            g_led.show(0, on ? 42 : 0, 0);
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        const auto mode = static_cast<rg::LedMode>(g_led_mode.load());
        switch (mode) {
            case rg::LedMode::ScanCyan: {
                const float s = 0.5f + 0.5f * std::sin(static_cast<float>(t) * 0.004f);
                const uint8_t b = static_cast<uint8_t>(4.0f + s * 24.0f);
                g_led.show(0, static_cast<uint8_t>(b * 0.7f), b);
                break;
            }
            case rg::LedMode::ClearGreen: {
                g_led.show(0, 18, 4);
                break;
            }
            case rg::LedMode::ReviewAmber: {
                const float s = 0.5f + 0.5f * std::sin(static_cast<float>(t) * 0.010f);
                const uint8_t v = static_cast<uint8_t>(4.0f + s * 36.0f);
                g_led.show(v, static_cast<uint8_t>(v * 0.45f), 0);
                break;
            }
            case rg::LedMode::AlertRed: {
                const bool on = ((t / 130u) % 2u) == 0;
                g_led.show(on ? 52 : 6, 0, 0);
                break;
            }
            case rg::LedMode::FinderLock: {
                // Geiger flash rate scales from 1.5 Hz (prox 0) to 14 Hz (prox 100).
                const uint8_t prox = g_led_prox.load();
                const uint32_t period_ms = static_cast<uint32_t>(660.0f - (prox / 100.0f) * 588.0f);
                const uint32_t half = period_ms > 20 ? (period_ms / 2) : 10;
                const bool on = ((t % period_ms) < half);
                if (on) {
                    const uint8_t r = static_cast<uint8_t>(14 + (prox * 46) / 100);
                    const uint8_t b = static_cast<uint8_t>(prox < 60 ? ((60 - prox) * 20) / 60 : 0);
                    g_led.show(r, 0, b);
                } else {
                    g_led.show(0, 0, 0);
                }
                break;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// ---------- BOOT Button Task on GPIO28 ----------
static void button_task(void*) {
    gpio_config_t io = {};
    io.pin_bit_mask = 1ULL << RG_BTN_GPIO;
    io.mode = GPIO_MODE_INPUT;
    io.pull_up_en = GPIO_PULLUP_ENABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&io);

    bool pressed = false;
    uint32_t press_start = 0;
    bool long_fired = false;

    while (true) {
        const bool down = (gpio_get_level(static_cast<gpio_num_t>(RG_BTN_GPIO)) == 0);
        const uint32_t t = now_ms();
        if (down && !pressed) {
            pressed = true;
            press_start = t;
            long_fired = false;
        } else if (down && pressed && !long_fired && (t - press_start >= 1200u)) {
            long_fired = true;
            g_btn_long_pending.store(true);
        } else if (!down && pressed) {
            if (!long_fired && (t - press_start >= 35u)) {
                g_btn_short_pending.store(true);
            }
            pressed = false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// ---------- Wi-Fi Promiscuous Callback (Passive Only) ----------
static void IRAM_ATTR wifi_sniffer_cb(void* buf, wifi_promiscuous_pkt_type_t) {
    if (!buf || !g_rx_queue) return;
    const auto* pkt = static_cast<const wifi_promiscuous_pkt_t*>(buf);
    const auto& ctrl = pkt->rx_ctrl;
    if (ctrl.sig_len < 24) return;

    RxEvent ev = {};
    ev.kind = EventKind::Wifi;
    ev.band = static_cast<rg::Band>(g_cur_band.load());
    ev.channel = g_cur_channel.load();
    ev.rssi = ctrl.rssi;
    ev.sig_len = ctrl.sig_len;
    ev.ts_ms = now_ms();
    const size_t copy_n = ctrl.sig_len < kCaptureSnapLen ? ctrl.sig_len : kCaptureSnapLen;
    ev.cap_len = static_cast<uint16_t>(copy_n);
    std::memcpy(ev.data, pkt->payload, copy_n);

    if (xQueueSend(g_rx_queue, &ev, 0) != pdTRUE) {
        g_dropped_events.fetch_add(1, std::memory_order_relaxed);
    }
}

// ---------- NimBLE Passive Observer ----------
static int ble_gap_event_cb(struct ble_gap_event* event, void*) {
    if (!event || event->type != BLE_GAP_EVENT_DISC || !g_rx_queue) {
        return 0;
    }
    const auto& d = event->disc;
    RxEvent ev = {};
    ev.kind = EventKind::Ble;
    ev.band = rg::Band::Ble;
    ev.channel = 0;
    ev.rssi = d.rssi;
    ev.ts_ms = now_ms();
    // NimBLE stores addr LSB-first; reverse to canonical MSB-first.
    for (int i = 0; i < 6; ++i) {
        ev.mac[i] = d.addr.val[5 - i];
    }
    const size_t copy_n = d.length_data < kCaptureSnapLen ? d.length_data : kCaptureSnapLen;
    ev.cap_len = static_cast<uint16_t>(copy_n);
    ev.sig_len = d.length_data;
    if (copy_n > 0 && d.data) {
        std::memcpy(ev.data, d.data, copy_n);
    }
    if (xQueueSend(g_rx_queue, &ev, 0) != pdTRUE) {
        g_dropped_events.fetch_add(1, std::memory_order_relaxed);
    }
    return 0;
}

static void ble_on_sync() {
    uint8_t addr_type = BLE_OWN_ADDR_PUBLIC;
    if (ble_hs_id_infer_auto(0, &addr_type) == 0) {
        g_ble_addr_type.store(addr_type);
    }
    g_ble_synced.store(true);
}

static void nimble_host_task(void*) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void ble_start_passive(uint32_t duration_ms) {
    if (!g_ble_synced.load() || g_ble_active.load()) return;
    struct ble_gap_disc_params params = {};
    params.passive = 1;            // STRICTLY passive — zero SCAN_REQ transmissions
    params.filter_duplicates = 0;  // Keep RSSI samples fresh for Geiger proximity
    params.limited = 0;
    params.itvl = 0x50;            // 50 ms
    params.window = 0x50;          // 50 ms
    const int rc = ble_gap_disc(g_ble_addr_type.load(),
                                static_cast<int32_t>(duration_ms),
                                &params, ble_gap_event_cb, nullptr);
    if (rc == 0) {
        g_ble_active.store(true);
    }
}

static void ble_stop_passive() {
    if (g_ble_active.load()) {
        ble_gap_disc_cancel();
        g_ble_active.store(false);
    }
}

// ---------- Analyzer Task ----------
static void analyzer_task(void*) {
    RxEvent ev;
    while (true) {
        if (xQueueReceive(g_rx_queue, &ev, pdMS_TO_TICKS(50)) == pdTRUE) {
            if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
                if (ev.kind == EventKind::Wifi) {
                    g_engine.ingest_wifi(ev.data, ev.cap_len, ev.sig_len,
                                         ev.band, ev.channel, ev.rssi, ev.ts_ms);
                } else {
                    g_engine.ingest_ble(ev.mac, ev.data, ev.cap_len, ev.rssi, ev.ts_ms);
                }
                xSemaphoreGive(g_engine_mtx);
            }
        }
    }
}

// ---------- Privacy-Safe JSON Telemetry ----------
// Masks middle MAC octets so live screen recordings never leak neighbor PII.
static void print_device_json(const rg::DeviceEntry& d) {
    const uint32_t up_kbps_x10 = d.uplink_bps / 100u;
    const uint32_t dn_kbps_x10 = d.downlink_bps / 100u;
    const uint8_t prox = rg::rssi_to_proximity(d.ema_rssi);
    std::printf(
        "{\"id\":\"%08lx\",\"oui\":\"%02X:%02X:%02X:**:**:%02X\",\"band\":\"%s\","
        "\"ch\":%u,\"rssi\":%d,\"peak\":%d,\"prox\":%u,"
        "\"up_kbps\":%lu.%lu,\"dn_kbps\":%lu.%lu,\"spike\":%.2f,"
        "\"vendor\":\"%s\",\"cat\":\"%s\",\"ble\":\"%s\","
        "\"risk\":%u,\"tier\":\"%s\",\"reasons\":%u,"
        "\"cycles\":%lu,\"pkts\":%lu,\"hidden\":%s,\"trusted\":%s}",
        static_cast<unsigned long>(d.short_id),
        d.mac[0], d.mac[1], d.mac[2], d.mac[5],
        rg::band_name(d.band),
        static_cast<unsigned>(d.channel),
        static_cast<int>(std::lround(d.ema_rssi)),
        static_cast<int>(d.peak_rssi),
        static_cast<unsigned>(prox),
        static_cast<unsigned long>(up_kbps_x10 / 10u),
        static_cast<unsigned long>(up_kbps_x10 % 10u),
        static_cast<unsigned long>(dn_kbps_x10 / 10u),
        static_cast<unsigned long>(dn_kbps_x10 % 10u),
        static_cast<double>(d.spike_ratio),
        d.vendor,
        rg::vendor_cat_name(d.vendor_cat),
        rg::ble_kind_name(d.ble_kind),
        static_cast<unsigned>(d.risk_score),
        rg::risk_tier_name(d.risk_tier),
        static_cast<unsigned>(d.reasons),
        static_cast<unsigned long>(d.seen_cycles),
        static_cast<unsigned long>(d.pkt_count),
        d.hidden_ssid ? "true" : "false",
        d.trusted ? "true" : "false");
}

static void emit_cycle_json() {
    const uint32_t t = now_ms();
    if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(100)) != pdTRUE) return;
    g_engine.tick(t, 1200);
    const rg::EngineStats s = g_engine.stats(t, 60000);
    const rg::DeviceEntry* top[18];
    const size_t n = g_engine.get_top_devices(top, 18, t, 60000);
    const rg::LedMode mode = g_engine.recommended_led_mode();
    g_led_mode.store(static_cast<uint8_t>(mode));

    std::printf(
        "{\"type\":\"cycle\",\"board\":\"%s\",\"has5g\":%s,\"cycle\":%lu,\"ts\":%lu,"
        "\"f24\":%lu,\"f5\":%lu,\"ble\":%lu,\"dropped\":%lu,"
        "\"active\":%lu,\"a24\":%lu,\"a5\":%lu,\"able\":%lu,"
        "\"review\":%lu,\"alert\":%lu,\"trusted\":%lu,\"devs\":[",
        RG_BOARD_NAME,
        RG_HAS_5GHZ ? "true" : "false",
        static_cast<unsigned long>(s.cycle),
        static_cast<unsigned long>(t),
        static_cast<unsigned long>(s.total_wifi_24g_frames),
        static_cast<unsigned long>(s.total_wifi_5g_frames),
        static_cast<unsigned long>(s.total_ble_advs),
        static_cast<unsigned long>(g_dropped_events.load()),
        static_cast<unsigned long>(s.active_devices),
        static_cast<unsigned long>(s.active_24g),
        static_cast<unsigned long>(s.active_5g),
        static_cast<unsigned long>(s.active_ble),
        static_cast<unsigned long>(s.review_count),
        static_cast<unsigned long>(s.alert_count),
        static_cast<unsigned long>(s.trusted_count));
    for (size_t i = 0; i < n; ++i) {
        if (i > 0) std::putchar(',');
        print_device_json(*top[i]);
    }
    std::printf("]}\n");
    std::fflush(stdout);
    xSemaphoreGive(g_engine_mtx);
}

static void emit_lock_json() {
    const uint32_t t = now_ms();
    if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(50)) != pdTRUE) return;
    const rg::LockTarget lt = g_engine.lock_target();
    if (!lt.active) {
        xSemaphoreGive(g_engine_mtx);
        return;
    }
    g_engine.tick_device(lt.short_id, t, 500);
    const rg::DeviceEntry* d = g_engine.locked_entry();
    if (d) {
        const uint8_t prox = rg::rssi_to_proximity(d->ema_rssi);
        g_led_prox.store(prox);
        g_led_mode.store(static_cast<uint8_t>(rg::LedMode::FinderLock));
        std::printf("{\"type\":\"lock\",\"ts\":%lu,\"dev\":", static_cast<unsigned long>(t));
        print_device_json(*d);
        std::printf("}\n");
        std::fflush(stdout);
    }
    xSemaphoreGive(g_engine_mtx);
}

// ---------- Serial Command Handler ----------
static void handle_command(const char* line) {
    while (*line == ' ' || *line == '\t') ++line;
    if (*line == '\0') return;

    if (std::strcmp(line, "STATUS") == 0) {
        emit_cycle_json();
    } else if (std::strcmp(line, "TRUST") == 0) {
        size_t n = 0;
        if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
            n = g_engine.trust_nearby(now_ms(), -48);
            xSemaphoreGive(g_engine_mtx);
        }
        g_trust_flash_until_ms.store(now_ms() + 750u);
        std::printf("{\"type\":\"event\",\"cmd\":\"TRUST\",\"added\":%lu}\n",
                    static_cast<unsigned long>(n));
        std::fflush(stdout);
    } else if (std::strcmp(line, "CLEAR") == 0) {
        if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
            g_engine.clear_trust();
            xSemaphoreGive(g_engine_mtx);
        }
        std::printf("{\"type\":\"event\",\"cmd\":\"CLEAR\"}\n");
        std::fflush(stdout);
    } else if (std::strcmp(line, "PAUSE") == 0) {
        g_paused.store(true);
        std::printf("{\"type\":\"event\",\"cmd\":\"PAUSE\"}\n");
        std::fflush(stdout);
    } else if (std::strcmp(line, "RESUME") == 0) {
        g_paused.store(false);
        std::printf("{\"type\":\"event\",\"cmd\":\"RESUME\"}\n");
        std::fflush(stdout);
    } else if (std::strcmp(line, "UNLOCK") == 0) {
        if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
            g_engine.unlock();
            g_led_mode.store(static_cast<uint8_t>(g_engine.recommended_led_mode()));
            xSemaphoreGive(g_engine_mtx);
        }
        g_lock_update_seq.fetch_add(1);
        std::printf("{\"type\":\"event\",\"cmd\":\"UNLOCK\"}\n");
        std::fflush(stdout);
    } else if (std::strncmp(line, "LOCK ", 5) == 0) {
        const char* arg = line + 5;
        bool ok = false;
        if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
            if (std::strcmp(arg, "AUTO") == 0) {
                ok = g_engine.lock_strongest_suspect(now_ms());
            } else {
                const uint32_t id = static_cast<uint32_t>(std::strtoul(arg, nullptr, 16));
                ok = (id != 0) && g_engine.lock_by_id(id);
            }
            if (ok) {
                g_led_mode.store(static_cast<uint8_t>(rg::LedMode::FinderLock));
            }
            xSemaphoreGive(g_engine_mtx);
        }
        g_lock_update_seq.fetch_add(1);
        std::printf("{\"type\":\"event\",\"cmd\":\"LOCK\",\"ok\":%s}\n", ok ? "true" : "false");
        std::fflush(stdout);
    } else {
        std::printf("{\"type\":\"event\",\"cmd\":\"UNKNOWN\",\"msg\":\"try STATUS|TRUST|CLEAR|LOCK AUTO|LOCK <hex>|UNLOCK|PAUSE|RESUME\"}\n");
        std::fflush(stdout);
    }
}

static void poll_usb_commands() {
    static char buf[96];
    static size_t pos = 0;
    uint8_t chunk[32];
    const int n = usb_serial_jtag_read_bytes(chunk, sizeof(chunk), 0);
    for (int i = 0; i < n; ++i) {
        const char c = static_cast<char>(chunk[i]);
        if (c == '\r' || c == '\n') {
            if (pos > 0) {
                buf[pos] = '\0';
                handle_command(buf);
                pos = 0;
            }
        } else if (pos + 1 < sizeof(buf)) {
            buf[pos++] = c;
        }
    }

    if (g_btn_short_pending.exchange(false)) {
        if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
            const bool active = g_engine.lock_target().active;
            if (active) {
                g_engine.unlock();
                g_led_mode.store(static_cast<uint8_t>(g_engine.recommended_led_mode()));
                std::printf("{\"type\":\"event\",\"cmd\":\"UNLOCK\",\"src\":\"button\"}\n");
            } else if (g_engine.lock_strongest_suspect(now_ms())) {
                g_led_mode.store(static_cast<uint8_t>(rg::LedMode::FinderLock));
                std::printf("{\"type\":\"event\",\"cmd\":\"LOCK\",\"src\":\"button\",\"ok\":true}\n");
            } else {
                std::printf("{\"type\":\"event\",\"cmd\":\"LOCK\",\"src\":\"button\",\"ok\":false}\n");
            }
            std::fflush(stdout);
            xSemaphoreGive(g_engine_mtx);
        }
        g_lock_update_seq.fetch_add(1);
    }

    if (g_btn_long_pending.exchange(false)) {
        handle_command("TRUST");
    }
}

// ---------- Radio Init & Time-Division Sweep Loop ----------
static void init_wifi_passive() {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    wifi_promiscuous_filter_t filter = {};
    filter.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA;
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_filter(&filter));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_rx_cb(&wifi_sniffer_cb));
}

static void init_ble_passive() {
    if (nimble_port_init() != ESP_OK) {
        ESP_LOGW(kTag, "NimBLE init failed; continuing with Wi-Fi only");
        return;
    }
    ble_hs_cfg.sync_cb = ble_on_sync;
    nimble_port_freertos_init(nimble_host_task);
}

static void hop_wifi_band(rg::Band band, const uint8_t* channels, size_t count, uint32_t dwell_ms) {
#if RG_HAS_5GHZ
    const wifi_band_mode_t bm = (band == rg::Band::Wifi5G)
                                    ? WIFI_BAND_MODE_5G_ONLY
                                    : WIFI_BAND_MODE_2G_ONLY;
    esp_wifi_set_band_mode(bm);
#endif
    g_cur_band.store(static_cast<uint8_t>(band));
    if (esp_wifi_set_promiscuous(true) != ESP_OK) {
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        poll_usb_commands();
        if (g_paused.load() || g_engine.lock_target().active) break;
        const uint8_t ch = channels[i];
        g_cur_channel.store(ch);
        if (esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE) != ESP_OK) {
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(dwell_ms));
    }
    esp_wifi_set_promiscuous(false);
}

static void run_lock_loop() {
    rg::LockTarget lt = {};
    if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
        lt = g_engine.lock_target();
        xSemaphoreGive(g_engine_mtx);
    }
    if (!lt.active) return;

    const uint32_t seq_start = g_lock_update_seq.load();
    ble_stop_passive();
    esp_wifi_set_promiscuous(false);

    if (lt.band == rg::Band::Ble) {
        ble_start_passive(BLE_HS_FOREVER);
    } else {
#if RG_HAS_5GHZ
        esp_wifi_set_band_mode(lt.band == rg::Band::Wifi5G
                                   ? WIFI_BAND_MODE_5G_ONLY
                                   : WIFI_BAND_MODE_2G_ONLY);
#endif
        g_cur_band.store(static_cast<uint8_t>(lt.band));
        g_cur_channel.store(lt.channel);
        esp_wifi_set_channel(lt.channel, WIFI_SECOND_CHAN_NONE);
        esp_wifi_set_promiscuous(true);
    }

    while (g_lock_update_seq.load() == seq_start) {
        poll_usb_commands();
        if (!g_engine.lock_target().active) break;
        emit_lock_json();
        vTaskDelay(pdMS_TO_TICKS(125));
    }

    esp_wifi_set_promiscuous(false);
    ble_stop_passive();
}

extern "C" void app_main(void) {
    // Reduce noisy IDF boot logs so USB JSON stream stays crisp.
    esp_log_level_set("*", ESP_LOG_WARN);
    esp_log_level_set(kTag, ESP_LOG_INFO);

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    usb_serial_jtag_driver_config_t usb_cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    usb_cfg.rx_buffer_size = 256;
    usb_cfg.tx_buffer_size = 256;
    usb_serial_jtag_driver_install(&usb_cfg);

    g_engine_mtx = xSemaphoreCreateMutex();
    g_rx_queue = xQueueCreate(kRxQueueDepth, sizeof(RxEvent));

    g_led.init(RG_LED_GPIO);
    xTaskCreate(led_task, "rg_led", 2560, nullptr, 3, nullptr);
    xTaskCreate(button_task, "rg_btn", 2048, nullptr, 3, nullptr);
    xTaskCreate(analyzer_task, "rg_analyze", 4096, nullptr, 5, nullptr);

    init_wifi_passive();
    init_ble_passive();

    std::printf(
        "{\"type\":\"boot\",\"app\":\"RoomGuard\",\"ver\":\"0.1.0\",\"board\":\"%s\","
        "\"has5g\":%s,\"led_gpio\":%d,\"btn_gpio\":%d,\"passive\":true}\n",
        RG_BOARD_NAME,
        RG_HAS_5GHZ ? "true" : "false",
        RG_LED_GPIO,
        RG_BTN_GPIO);
    std::fflush(stdout);

    // Give NimBLE a moment to sync before first BLE slot.
    vTaskDelay(pdMS_TO_TICKS(300));

    while (true) {
        poll_usb_commands();
        if (g_engine.lock_target().active) {
            run_lock_loop();
            continue;
        }
        if (g_paused.load()) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
            g_engine.begin_cycle();
            xSemaphoreGive(g_engine_mtx);
        }

        // Slot A: 2.4 GHz passive sweep
        hop_wifi_band(rg::Band::Wifi24G, kChannels24G, sizeof(kChannels24G), 80);

#if RG_HAS_5GHZ
        // Slot B: 5 GHz passive sweep (ESP32-C5 exclusive moat!)
        if (!g_paused.load() && !g_engine.lock_target().active) {
            hop_wifi_band(rg::Band::Wifi5G, kChannels5G, sizeof(kChannels5G), 80);
        }
#endif

        // Slot C: BLE 5 passive sweep (Wi-Fi promiscuous strictly OFF for coexistence stability)
        if (!g_paused.load() && !g_engine.lock_target().active) {
            ble_start_passive(1100);
            const uint32_t end = now_ms() + 1150u;
            while (now_ms() < end && !g_paused.load() && !g_engine.lock_target().active) {
                poll_usb_commands();
                vTaskDelay(pdMS_TO_TICKS(40));
            }
            ble_stop_passive();
        }

        if (!g_engine.lock_target().active) {
            emit_cycle_json();
        }
    }
}
