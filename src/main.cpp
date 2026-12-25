#include "rg_core.hpp"
#include "web_index_gz.hpp"

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "driver/gpio.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "driver/usb_serial_jtag.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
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

#define RG_FW_VERSION "0.3.0"

static constexpr const char* kTag = "roomguard";
static constexpr size_t kCaptureSnapLen = 96;
static constexpr size_t kRxQueueDepth = 64;
static constexpr uint8_t kSoftApChannel = 6;
static constexpr size_t kMaxTrackedClients = 4;
static constexpr size_t kStateJsonCap = 10240;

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
static SemaphoreHandle_t g_json_mtx = nullptr;
static QueueHandle_t g_rx_queue = nullptr;
static char g_state_json[kStateJsonCap] = "{}";

static uint8_t g_own_ap_mac[6] = {0};
static uint8_t g_own_sta_mac[6] = {0};
static uint8_t g_own_ble_mac[6] = {0};
static char g_ap_ssid[32] = "RoomGuard-192.168.4.1";
static std::atomic<bool> g_ap_enabled{true};
static std::atomic<bool> g_ap_mode_dirty{false};
static std::atomic<uint8_t> g_ap_clients{0};
static std::atomic<uint32_t> g_ap_stay_home_until_ms{0};
static esp_netif_t* g_ap_netif = nullptr;
static std::atomic<bool> g_ap_client_used[kMaxTrackedClients];
static volatile uint8_t g_ap_client_macs[kMaxTrackedClients][6] = {};
static httpd_handle_t g_httpd = nullptr;
static volatile bool g_dns_running = false;
static TaskHandle_t g_dns_task = nullptr;
static TaskHandle_t g_mdns_task = nullptr;
static QueueHandle_t g_cmd_queue = nullptr;

static std::atomic<bool> g_ble_synced{false};
static std::atomic<uint8_t> g_ble_addr_type{BLE_OWN_ADDR_PUBLIC};
static std::atomic<bool> g_ble_active{false};
static std::atomic<uint16_t> g_ble_conn_handle{BLE_HS_CONN_HANDLE_NONE};
static uint16_t g_ble_tx_handle = 0;
static std::atomic<uint8_t> g_cur_band{static_cast<uint8_t>(rg::Band::Wifi24G)};
static std::atomic<uint8_t> g_cur_channel{kSoftApChannel};
static std::atomic<bool> g_paused{false};
static std::atomic<uint32_t> g_trust_flash_until_ms{0};
static std::atomic<uint32_t> g_dropped_events{0};
static std::atomic<uint32_t> g_scan_errors{0};
static std::atomic<int32_t> g_last_scan_err{0};
static std::atomic<uint8_t> g_led_mode{static_cast<uint8_t>(rg::LedMode::ScanCyan)};
static std::atomic<uint8_t> g_led_prox{0};
static std::atomic<bool> g_btn_short_pending{false};
static std::atomic<bool> g_btn_long_pending{false};
static std::atomic<uint32_t> g_lock_update_seq{0};

static inline uint32_t now_ms() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
}

static inline bool IRAM_ATTR mac_eq_raw(const uint8_t* a, const uint8_t* b) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] &&
           a[3] == b[3] && a[4] == b[4] && a[5] == b[5];
}

static inline bool IRAM_ATTR is_self_or_client_mac(const uint8_t* mac) {
    if (mac_eq_raw(mac, g_own_ap_mac) || mac_eq_raw(mac, g_own_sta_mac)) {
        return true;
    }
    for (size_t i = 0; i < kMaxTrackedClients; ++i) {
        if (g_ap_client_used[i].load(std::memory_order_relaxed)) {
            const uint8_t* cm = const_cast<const uint8_t*>(g_ap_client_macs[i]);
            if (mac_eq_raw(mac, cm)) return true;
        }
    }
    return false;
}

static void add_ap_client(const uint8_t mac[6]) {
    for (size_t i = 0; i < kMaxTrackedClients; ++i) {
        if (g_ap_client_used[i].load() &&
            mac_eq_raw(mac, const_cast<const uint8_t*>(g_ap_client_macs[i]))) {
            return;
        }
    }
    for (size_t i = 0; i < kMaxTrackedClients; ++i) {
        if (!g_ap_client_used[i].load()) {
            for (int j = 0; j < 6; ++j) g_ap_client_macs[i][j] = mac[j];
            g_ap_client_used[i].store(true);
            break;
        }
    }
}

static void remove_ap_client(const uint8_t mac[6]) {
    for (size_t i = 0; i < kMaxTrackedClients; ++i) {
        if (g_ap_client_used[i].load() &&
            mac_eq_raw(mac, const_cast<const uint8_t*>(g_ap_client_macs[i]))) {
            g_ap_client_used[i].store(false);
        }
    }
}

static void wifi_event_handler(void*, esp_event_base_t base, int32_t event_id, void* event_data) {
    if (base != WIFI_EVENT || !event_data) return;
    if (event_id == WIFI_EVENT_AP_STACONNECTED) {
        const auto* e = static_cast<const wifi_event_ap_staconnected_t*>(event_data);
        add_ap_client(e->mac);
        g_ap_clients.fetch_add(1);
        // Stay on SoftAP home channel for 5.5s so DHCP, DNS, captive popup & UI load uninterrupted.
        g_ap_stay_home_until_ms.store(now_ms() + 5500u);
    } else if (event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        const auto* e = static_cast<const wifi_event_ap_stadisconnected_t*>(event_data);
        remove_ap_client(e->mac);
        uint8_t cur = g_ap_clients.load();
        if (cur > 0) g_ap_clients.store(static_cast<uint8_t>(cur - 1));
    }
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
        const uint32_t grb = (static_cast<uint32_t>(g) << 16) |
                             (static_cast<uint32_t>(r) << 8) |
                             static_cast<uint32_t>(b);
        for (int i = 0; i < 24; ++i) {
            const bool bit = ((grb >> (23 - i)) & 1u) != 0;
            rmt_symbol_word_t w = {};
            if (bit) {
                w.duration0 = 9;
                w.level0 = 1;
                w.duration1 = 3;
                w.level1 = 0;
            } else {
                w.duration0 = 3;
                w.level0 = 1;
                w.duration1 = 9;
                w.level1 = 0;
            }
            symbols[i] = w;
        }
        rmt_symbol_word_t rst = {};
        rst.duration0 = 400;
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

// ---------- Wi-Fi Promiscuous Callback (Passive Only + Self-Filter) ----------
static void IRAM_ATTR wifi_sniffer_cb(void* buf, wifi_promiscuous_pkt_type_t) {
    if (!buf || !g_rx_queue) return;
    const auto* pkt = static_cast<const wifi_promiscuous_pkt_t*>(buf);
    const auto& ctrl = pkt->rx_ctrl;
    if (ctrl.sig_len < 24) return;

    const uint8_t* p = pkt->payload;
    if (is_self_or_client_mac(p + 4) ||
        is_self_or_client_mac(p + 10) ||
        is_self_or_client_mac(p + 16)) {
        return;
    }

    RxEvent ev = {};
    ev.kind = EventKind::Wifi;
    const uint8_t pkt_ch = static_cast<uint8_t>(ctrl.channel);
    if (pkt_ch >= 36) {
        ev.band = rg::Band::Wifi5G;
        ev.channel = pkt_ch;
    } else if (pkt_ch >= 1 && pkt_ch <= 14) {
        ev.band = rg::Band::Wifi24G;
        ev.channel = pkt_ch;
    } else {
        ev.band = static_cast<rg::Band>(g_cur_band.load());
        ev.channel = g_cur_channel.load();
    }
    ev.rssi = ctrl.rssi;
    ev.sig_len = ctrl.sig_len;
    ev.ts_ms = now_ms();
    const size_t copy_n = ctrl.sig_len < kCaptureSnapLen ? ctrl.sig_len : kCaptureSnapLen;
    ev.cap_len = static_cast<uint16_t>(copy_n);
    std::memcpy(ev.data, p, copy_n);

    if (xQueueSend(g_rx_queue, &ev, 0) != pdTRUE) {
        g_dropped_events.fetch_add(1, std::memory_order_relaxed);
    }
}

// ---------- NimBLE GATT Server + Passive Observer ----------
// 4f9a0001-8c3e-4b2a-9d11-7e6f52473033 (Service)
// 4f9a0002-8c3e-4b2a-9d11-7e6f52473033 (TX Read + Notify JSON lines)
// 4f9a0003-8c3e-4b2a-9d11-7e6f52473033 (RX Write / WriteNoRsp commands)
static const ble_uuid128_t kRgSvcUuid = BLE_UUID128_INIT(
    0x33, 0x30, 0x47, 0x52, 0x6f, 0x7e, 0x11, 0x9d,
    0x2a, 0x4b, 0x3e, 0x8c, 0x01, 0x00, 0x9a, 0x4f);
static const ble_uuid128_t kRgTxUuid = BLE_UUID128_INIT(
    0x33, 0x30, 0x47, 0x52, 0x6f, 0x7e, 0x11, 0x9d,
    0x2a, 0x4b, 0x3e, 0x8c, 0x02, 0x00, 0x9a, 0x4f);
static const ble_uuid128_t kRgRxUuid = BLE_UUID128_INIT(
    0x33, 0x30, 0x47, 0x52, 0x6f, 0x7e, 0x11, 0x9d,
    0x2a, 0x4b, 0x3e, 0x8c, 0x03, 0x00, 0x9a, 0x4f);

static void ble_start_advertising();

static int ble_gatt_tx_access(uint16_t, uint16_t, struct ble_gatt_access_ctxt* ctxt, void*) {
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        static constexpr const char* kHello = "{\"type\":\"hello\",\"ver\":\"" RG_FW_VERSION "\"}";
        const int rc = os_mbuf_append(ctxt->om, kHello, static_cast<uint16_t>(std::strlen(kHello)));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return 0;
}

static int ble_gatt_rx_access(uint16_t, uint16_t, struct ble_gatt_access_ctxt* ctxt, void*) {
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR && g_cmd_queue) {
        char cmd[64] = {0};
        uint16_t out_len = 0;
        const uint16_t max_copy = static_cast<uint16_t>(sizeof(cmd) - 1);
        if (ble_hs_mbuf_to_flat(ctxt->om, cmd, max_copy, &out_len) == 0 && out_len > 0) {
            cmd[out_len] = '\0';
            while (out_len > 0 && (cmd[out_len - 1] == '\r' || cmd[out_len - 1] == '\n' || cmd[out_len - 1] == ' ')) {
                cmd[--out_len] = '\0';
            }
            if (out_len > 0) {
                xQueueSend(g_cmd_queue, cmd, 0);
            }
        }
    }
    return 0;
}

static const struct ble_gatt_chr_def kRgGattChrs[] = {
    {
        &kRgTxUuid.u,
        ble_gatt_tx_access,
        nullptr,
        nullptr,
        static_cast<ble_gatt_chr_flags>(BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY),
        0,
        &g_ble_tx_handle,
        nullptr,
    },
    {
        &kRgRxUuid.u,
        ble_gatt_rx_access,
        nullptr,
        nullptr,
        static_cast<ble_gatt_chr_flags>(BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP),
        0,
        nullptr,
        nullptr,
    },
    {nullptr, nullptr, nullptr, nullptr, 0, 0, nullptr, nullptr},
};

static const struct ble_gatt_svc_def kRgGattSvcs[] = {
    {BLE_GATT_SVC_TYPE_PRIMARY, &kRgSvcUuid.u, nullptr, kRgGattChrs},
    {0, nullptr, nullptr, nullptr},
};

static void ble_notify_line(const char* json, size_t len) {
    const uint16_t conn = g_ble_conn_handle.load();
    if (conn == BLE_HS_CONN_HANDLE_NONE || g_ble_tx_handle == 0 || !json || len == 0) return;

    const uint16_t mtu = ble_att_mtu(conn);
    size_t max_chunk = (mtu > 6) ? static_cast<size_t>(mtu - 3) : 20u;
    if (max_chunk > 180u) max_chunk = 180u;

    size_t off = 0;
    uint32_t chunks = 0;
    while (off <= len) {
        char pkt[181];
        size_t n = 0;
        if (off < len) {
            n = len - off;
            if (n > max_chunk) n = max_chunk;
            std::memcpy(pkt, json + off, n);
            off += n;
            if (off == len && n < max_chunk) {
                pkt[n++] = '\n';
                off = len + 1;
            }
        } else {
            pkt[0] = '\n';
            n = 1;
            off = len + 1;
        }
        struct os_mbuf* om = ble_hs_mbuf_from_flat(pkt, static_cast<uint16_t>(n));
        if (!om) break;
        if (ble_gatts_notify_custom(conn, g_ble_tx_handle, om) != 0) break;
        if (++chunks % 3u == 0) {
            vTaskDelay(pdMS_TO_TICKS(6));
        }
    }
}

static int ble_gap_event_cb(struct ble_gap_event* event, void*) {
    if (!event) return 0;
    switch (event->type) {
        case BLE_GAP_EVENT_DISC: {
            if (!g_rx_queue) return 0;
            const auto& d = event->disc;
            uint8_t mac[6];
            for (int i = 0; i < 6; ++i) {
                mac[i] = d.addr.val[5 - i];
            }
            if (mac_eq_raw(mac, g_own_ble_mac)) return 0;
            RxEvent ev = {};
            ev.kind = EventKind::Ble;
            ev.band = rg::Band::Ble;
            ev.channel = 0;
            ev.rssi = d.rssi;
            ev.ts_ms = now_ms();
            std::memcpy(ev.mac, mac, 6);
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
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) {
                g_ble_conn_handle.store(event->connect.conn_handle);
            } else if (!g_ble_active.load()) {
                ble_start_advertising();
            }
            return 0;
        case BLE_GAP_EVENT_DISCONNECT:
            g_ble_conn_handle.store(BLE_HS_CONN_HANDLE_NONE);
            if (!g_ble_active.load()) {
                ble_start_advertising();
            }
            return 0;
        case BLE_GAP_EVENT_ADV_COMPLETE:
            if (g_ble_conn_handle.load() == BLE_HS_CONN_HANDLE_NONE && !g_ble_active.load()) {
                ble_start_advertising();
            }
            return 0;
        default:
            return 0;
    }
}

static void ble_start_advertising() {
    if (!g_ble_synced.load()) return;
    if (g_ble_conn_handle.load() != BLE_HS_CONN_HANDLE_NONE) return;
    if (ble_gap_adv_active()) return;

    struct ble_hs_adv_fields fields = {};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128 = &kRgSvcUuid;
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;
    if (ble_gap_adv_set_fields(&fields) != 0) return;

    struct ble_hs_adv_fields rsp = {};
    rsp.name = reinterpret_cast<const uint8_t*>("RoomGuard");
    rsp.name_len = 9;
    rsp.name_is_complete = 1;
    if (ble_gap_adv_rsp_set_fields(&rsp) != 0) return;

    struct ble_gap_adv_params adv_params = {};
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    adv_params.itvl_min = 0xA0;  // 100 ms
    adv_params.itvl_max = 0xF0;  // 150 ms
    ble_gap_adv_start(g_ble_addr_type.load(), nullptr, BLE_HS_FOREVER,
                      &adv_params, ble_gap_event_cb, nullptr);
}

static void ble_on_sync() {
    uint8_t addr_type = BLE_OWN_ADDR_PUBLIC;
    if (ble_hs_id_infer_auto(0, &addr_type) == 0) {
        g_ble_addr_type.store(addr_type);
    }
    uint8_t raw[6] = {0};
    if (ble_hs_id_copy_addr(g_ble_addr_type.load(), raw, nullptr) == 0) {
        for (int i = 0; i < 6; ++i) g_own_ble_mac[i] = raw[5 - i];
    }
    g_ble_synced.store(true);
    ble_start_advertising();
}

static void nimble_host_task(void*) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void ble_start_passive(uint32_t duration_ms) {
    if (!g_ble_synced.load() || g_ble_active.load()) return;
    if (ble_gap_adv_active()) {
        ble_gap_adv_stop();
    }
    struct ble_gap_disc_params params = {};
    params.passive = 1;            // STRICTLY passive — zero SCAN_REQ transmissions
    params.filter_duplicates = 0;
    params.limited = 0;
    params.itvl = 0x50;
    params.window = 0x50;
    const int rc = ble_gap_disc(g_ble_addr_type.load(),
                                static_cast<int32_t>(duration_ms),
                                &params, ble_gap_event_cb, nullptr);
    if (rc == 0) {
        g_ble_active.store(true);
    } else if (g_ble_conn_handle.load() == BLE_HS_CONN_HANDLE_NONE) {
        ble_start_advertising();
    }
}

static void ble_stop_passive() {
    if (g_ble_active.load()) {
        ble_gap_disc_cancel();
        g_ble_active.store(false);
    }
    if (g_ble_conn_handle.load() == BLE_HS_CONN_HANDLE_NONE) {
        ble_start_advertising();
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

// ---------- Privacy-Safe JSON Formatting ----------
static size_t append_fmt(char* dst, size_t cap, size_t pos, const char* fmt, ...) {
    if (pos >= cap) return cap > 0 ? cap - 1 : 0;
    va_list args;
    va_start(args, fmt);
    const int w = std::vsnprintf(dst + pos, cap - pos, fmt, args);
    va_end(args);
    if (w <= 0) return pos;
    if (pos + static_cast<size_t>(w) >= cap) return cap - 1;
    return pos + static_cast<size_t>(w);
}

static size_t format_device_json(char* dst, size_t cap, size_t pos, const rg::DeviceEntry& d) {
    const uint32_t up_kbps_x10 = d.uplink_bps / 100u;
    const uint32_t dn_kbps_x10 = d.downlink_bps / 100u;
    const uint8_t prox = rg::rssi_to_proximity(d.ema_rssi);
    return append_fmt(
        dst, cap, pos,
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

static void refresh_state_json(bool emit_serial, uint32_t tick_window_ms = 1200) {
    const uint32_t t = now_ms();
    static char tmp[kStateJsonCap];
    size_t pos = 0;

    if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(100)) != pdTRUE) return;
    if (tick_window_ms > 0) {
        g_engine.tick(t, tick_window_ms);
    }
    const rg::EngineStats s = g_engine.stats(t, 60000);
    const rg::DeviceEntry* top[18];
    const size_t n = g_engine.get_top_devices(top, 18, t, 60000);
    const rg::LedMode mode = g_engine.recommended_led_mode();
    g_led_mode.store(static_cast<uint8_t>(mode));

    const rg::LockTarget lt = g_engine.lock_target();
    const rg::DeviceEntry* locked = lt.active ? g_engine.locked_entry() : nullptr;
    if (locked) {
        g_led_prox.store(rg::rssi_to_proximity(locked->ema_rssi));
    }

    pos = append_fmt(
        tmp, sizeof(tmp), pos,
        "{\"type\":\"cycle\",\"ver\":\"%s\",\"board\":\"%s\",\"has5g\":%s,"
        "\"ap_on\":%s,\"ap_ssid\":\"%s\",\"ap_clients\":%u,"
        "\"ble_gatt\":true,\"ble_connected\":%s,"
        "\"cycle\":%lu,\"ts\":%lu,"
        "\"f24\":%lu,\"f5\":%lu,\"ble\":%lu,\"dropped\":%lu,"
        "\"scan_err\":%ld,\"scan_err_cnt\":%lu,"
        "\"active\":%lu,\"a24\":%lu,\"a5\":%lu,\"able\":%lu,"
        "\"review\":%lu,\"alert\":%lu,\"trusted\":%lu,\"devs\":[",
        RG_FW_VERSION,
        RG_BOARD_NAME,
        RG_HAS_5GHZ ? "true" : "false",
        g_ap_enabled.load() ? "true" : "false",
        g_ap_ssid,
        static_cast<unsigned>(g_ap_clients.load()),
        g_ble_conn_handle.load() != BLE_HS_CONN_HANDLE_NONE ? "true" : "false",
        static_cast<unsigned long>(s.cycle),
        static_cast<unsigned long>(t),
        static_cast<unsigned long>(s.total_wifi_24g_frames),
        static_cast<unsigned long>(s.total_wifi_5g_frames),
        static_cast<unsigned long>(s.total_ble_advs),
        static_cast<unsigned long>(g_dropped_events.load()),
        static_cast<long>(g_last_scan_err.load()),
        static_cast<unsigned long>(g_scan_errors.load()),
        static_cast<unsigned long>(s.active_devices),
        static_cast<unsigned long>(s.active_24g),
        static_cast<unsigned long>(s.active_5g),
        static_cast<unsigned long>(s.active_ble),
        static_cast<unsigned long>(s.review_count),
        static_cast<unsigned long>(s.alert_count),
        static_cast<unsigned long>(s.trusted_count));
    for (size_t i = 0; i < n; ++i) {
        if (i > 0) pos = append_fmt(tmp, sizeof(tmp), pos, ",");
        pos = format_device_json(tmp, sizeof(tmp), pos, *top[i]);
    }
    pos = append_fmt(tmp, sizeof(tmp), pos, "],\"lock_dev\":");
    if (locked) {
        pos = format_device_json(tmp, sizeof(tmp), pos, *locked);
    } else {
        pos = append_fmt(tmp, sizeof(tmp), pos, "null");
    }
    pos = append_fmt(tmp, sizeof(tmp), pos, "}");
    xSemaphoreGive(g_engine_mtx);

    if (g_json_mtx && xSemaphoreTake(g_json_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
        std::memcpy(g_state_json, tmp, pos + 1);
        xSemaphoreGive(g_json_mtx);
    }

    if (emit_serial) {
        std::fwrite(tmp, 1, pos, stdout);
        std::putchar('\n');
        std::fflush(stdout);
        ble_notify_line(tmp, pos);
    }
}

static void emit_lock_json() {
    const uint32_t t = now_ms();
    static char lbuf[768];
    size_t pos = 0;

    if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(50)) != pdTRUE) return;
    const rg::LockTarget lt = g_engine.lock_target();
    if (!lt.active) {
        xSemaphoreGive(g_engine_mtx);
        return;
    }
    g_engine.tick_device(lt.short_id, t, 450);
    const rg::DeviceEntry* d = g_engine.locked_entry();
    if (d) {
        const uint8_t prox = rg::rssi_to_proximity(d->ema_rssi);
        g_led_prox.store(prox);
        g_led_mode.store(static_cast<uint8_t>(rg::LedMode::FinderLock));
        pos = append_fmt(lbuf, sizeof(lbuf), pos, "{\"type\":\"lock\",\"ts\":%lu,\"dev\":",
                         static_cast<unsigned long>(t));
        pos = format_device_json(lbuf, sizeof(lbuf), pos, *d);
        pos = append_fmt(lbuf, sizeof(lbuf), pos, "}");
    }
    xSemaphoreGive(g_engine_mtx);

    if (pos > 0) {
        refresh_state_json(false, 0);
        std::fwrite(lbuf, 1, pos, stdout);
        std::putchar('\n');
        std::fflush(stdout);
        ble_notify_line(lbuf, pos);
    }
}

// ---------- Shared Serial / HTTP Command Handler ----------
static void handle_command_str(const char* line, char* resp, size_t resp_cap, bool print_serial) {
    while (*line == ' ' || *line == '\t') ++line;
    if (*line == '\0') return;

    char local[160];
    char* out = resp ? resp : local;
    size_t cap = resp ? resp_cap : sizeof(local);
    out[0] = '\0';

    if (std::strcmp(line, "STATUS") == 0) {
        refresh_state_json(print_serial, 1200);
        if (resp) {
            std::snprintf(out, cap, "{\"type\":\"event\",\"cmd\":\"STATUS\",\"ok\":true}");
        }
        return;
    } else if (std::strcmp(line, "TRUST") == 0) {
        size_t n = 0;
        if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
            n = g_engine.trust_nearby(now_ms(), -48);
            xSemaphoreGive(g_engine_mtx);
        }
        g_trust_flash_until_ms.store(now_ms() + 750u);
        std::snprintf(out, cap, "{\"type\":\"event\",\"cmd\":\"TRUST\",\"added\":%lu}",
                      static_cast<unsigned long>(n));
        refresh_state_json(false, 0);
    } else if (std::strcmp(line, "CLEAR") == 0) {
        if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
            g_engine.clear_trust();
            xSemaphoreGive(g_engine_mtx);
        }
        std::snprintf(out, cap, "{\"type\":\"event\",\"cmd\":\"CLEAR\"}");
        refresh_state_json(false, 0);
    } else if (std::strcmp(line, "PAUSE") == 0) {
        g_paused.store(true);
        std::snprintf(out, cap, "{\"type\":\"event\",\"cmd\":\"PAUSE\"}");
    } else if (std::strcmp(line, "RESUME") == 0) {
        g_paused.store(false);
        std::snprintf(out, cap, "{\"type\":\"event\",\"cmd\":\"RESUME\"}");
    } else if (std::strcmp(line, "AP ON") == 0) {
        g_ap_enabled.store(true);
        g_ap_mode_dirty.store(true);
        std::snprintf(out, cap, "{\"type\":\"event\",\"cmd\":\"AP\",\"on\":true,\"ssid\":\"%s\"}", g_ap_ssid);
    } else if (std::strcmp(line, "AP OFF") == 0) {
        g_ap_enabled.store(false);
        g_ap_mode_dirty.store(true);
        std::snprintf(out, cap, "{\"type\":\"event\",\"cmd\":\"AP\",\"on\":false}");
    } else if (std::strcmp(line, "UNLOCK") == 0) {
        if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
            g_engine.unlock();
            g_led_mode.store(static_cast<uint8_t>(g_engine.recommended_led_mode()));
            xSemaphoreGive(g_engine_mtx);
        }
        g_lock_update_seq.fetch_add(1);
        std::snprintf(out, cap, "{\"type\":\"event\",\"cmd\":\"UNLOCK\"}");
        refresh_state_json(false, 0);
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
        std::snprintf(out, cap, "{\"type\":\"event\",\"cmd\":\"LOCK\",\"ok\":%s}", ok ? "true" : "false");
        refresh_state_json(false, 0);
    } else {
        std::snprintf(out, cap,
                      "{\"type\":\"event\",\"cmd\":\"UNKNOWN\","
                      "\"msg\":\"STATUS|TRUST|CLEAR|LOCK AUTO|LOCK <hex>|UNLOCK|AP ON|AP OFF|PAUSE|RESUME\"}");
    }

    if (print_serial && out[0] != '\0') {
        std::printf("%s\n", out);
        std::fflush(stdout);
        ble_notify_line(out, std::strlen(out));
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
                handle_command_str(buf, nullptr, 0, true);
                pos = 0;
            }
        } else if (pos + 1 < sizeof(buf)) {
            buf[pos++] = c;
        }
    }

    if (g_cmd_queue) {
        char qcmd[64] = {0};
        while (xQueueReceive(g_cmd_queue, qcmd, 0) == pdTRUE) {
            handle_command_str(qcmd, nullptr, 0, true);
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
        refresh_state_json(false, 0);
    }

    if (g_btn_long_pending.exchange(false)) {
        handle_command_str("TRUST", nullptr, 0, true);
    }
}

// ---------- Captive Portal DNS Responder (UDP :53 -> 192.168.4.1) ----------
static void captive_dns_task(void*) {
    const int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        g_dns_task = nullptr;
        vTaskDelete(nullptr);
        return;
    }
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(53);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(sock);
        g_dns_task = nullptr;
        vTaskDelete(nullptr);
        return;
    }

    struct timeval tv = {0, 250000};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    uint8_t pkt[384];
    while (g_dns_running) {
        struct sockaddr_in client = {};
        socklen_t clen = sizeof(client);
        const int len = recvfrom(sock, pkt, sizeof(pkt) - 16, 0,
                                 reinterpret_cast<struct sockaddr*>(&client), &clen);
        if (len < 17) continue;
        // Skip QNAME safely
        int pos = 12;
        while (pos < len && pkt[pos] != 0) {
            const uint8_t l = pkt[pos];
            if ((l & 0xC0u) != 0) {
                pos = len;
                break;
            }
            pos += l + 1;
        }
        if (pos + 5 > len) continue;
        const uint16_t qtype = static_cast<uint16_t>((pkt[pos + 1] << 8) | pkt[pos + 2]);
        const uint16_t qclass = static_cast<uint16_t>((pkt[pos + 3] << 8) | pkt[pos + 4]);
        if (qclass != 1u) continue;
        const int q_end = pos + 5;

        // Authoritative NOERROR reply; return NODATA immediately for AAAA/HTTPS so phones never stall.
        pkt[2] = 0x85;  // QR=1, AA=1, RD=1
        pkt[3] = 0x80;  // RA=1, NOERROR
        pkt[8] = 0x00;
        pkt[9] = 0x00;
        pkt[10] = 0x00;
        pkt[11] = 0x00;

        if (qtype == 1u || qtype == 255u) {
            pkt[6] = 0x00;
            pkt[7] = 0x01;  // ANCOUNT = 1
            static constexpr uint8_t kAns[16] = {
                0xC0, 0x0C,              // Pointer to QNAME
                0x00, 0x01,              // TYPE A
                0x00, 0x01,              // CLASS IN
                0x00, 0x00, 0x00, 0x0A,  // TTL 10s
                0x00, 0x04,              // RDLENGTH 4
                192, 168, 4, 1           // 192.168.4.1
            };
            std::memcpy(pkt + q_end, kAns, sizeof(kAns));
            sendto(sock, pkt, q_end + sizeof(kAns), 0,
                   reinterpret_cast<struct sockaddr*>(&client), clen);
        } else {
            pkt[6] = 0x00;
            pkt[7] = 0x00;  // ANCOUNT = 0 (NODATA)
            sendto(sock, pkt, q_end, 0,
                   reinterpret_cast<struct sockaddr*>(&client), clen);
        }
    }

    close(sock);
    g_dns_task = nullptr;
    vTaskDelete(nullptr);
}

// ---------- Lightweight Multicast mDNS Responder (rg.local / roomguard.local / sao.local) ----------
static bool eq_ci(const char* a, const char* b) {
    while (*a && *b) {
        char ca = *a >= 'A' && *a <= 'Z' ? static_cast<char>(*a + 32) : *a;
        char cb = *b >= 'A' && *b <= 'Z' ? static_cast<char>(*b + 32) : *b;
        if (ca != cb) return false;
        ++a; ++b;
    }
    return *a == '\0' && *b == '\0';
}

static void mdns_responder_task(void*) {
    const int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        g_mdns_task = nullptr;
        vTaskDelete(nullptr);
        return;
    }
    int reuse = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(5353);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(sock);
        g_mdns_task = nullptr;
        vTaskDelete(nullptr);
        return;
    }

    struct ip_mreq mreq = {};
    mreq.imr_multiaddr.s_addr = inet_addr("224.0.0.251");
    mreq.imr_interface.s_addr = inet_addr("192.168.4.1");
    setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));

    struct timeval tv = {0, 250000};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in mcast_dst = {};
    mcast_dst.sin_family = AF_INET;
    mcast_dst.sin_port = htons(5353);
    mcast_dst.sin_addr.s_addr = inet_addr("224.0.0.251");

    uint8_t pkt[384];
    uint8_t resp[160];
    while (g_dns_running) {
        struct sockaddr_in client = {};
        socklen_t clen = sizeof(client);
        const int len = recvfrom(sock, pkt, sizeof(pkt), 0,
                                 reinterpret_cast<struct sockaddr*>(&client), &clen);
        if (len < 17) continue;
        const uint16_t flags = static_cast<uint16_t>((pkt[2] << 8) | pkt[3]);
        if ((flags & 0x8000u) != 0) continue;  // Skip responses

        // Decode first QNAME safely
        char qname[64];
        size_t qout = 0;
        int pos = 12;
        bool ok = true;
        while (pos < len && pkt[pos] != 0) {
            const uint8_t l = pkt[pos++];
            if ((l & 0xC0u) != 0 || pos + l > len) { ok = false; break; }
            if (qout > 0 && qout + 1 < sizeof(qname)) qname[qout++] = '.';
            if (qout + l >= sizeof(qname)) { ok = false; break; }
            for (uint8_t i = 0; i < l; ++i) qname[qout++] = static_cast<char>(pkt[pos++]);
        }
        if (!ok || pos + 5 > len) continue;
        qname[qout] = '\0';
        const int qname_end = pos + 1;
        const uint16_t qtype = static_cast<uint16_t>((pkt[qname_end] << 8) | pkt[qname_end + 1]);
        const uint16_t qclass = static_cast<uint16_t>((pkt[qname_end + 2] << 8) | pkt[qname_end + 3]);

        if ((qtype != 1u && qtype != 255u) || qout == 0) continue;
        if (!eq_ci(qname, "rg.local") && !eq_ci(qname, "roomguard.local") && !eq_ci(qname, "sao.local")) {
            continue;
        }

        const size_t qraw_len = static_cast<size_t>(qname_end - 12);
        if (12 + qraw_len + 14 > sizeof(resp)) continue;
        std::memset(resp, 0, 12);
        resp[0] = pkt[0]; resp[1] = pkt[1];
        resp[2] = 0x84; resp[3] = 0x00;  // Authoritative response
        resp[7] = 0x01;                  // ANCOUNT = 1
        std::memcpy(resp + 12, pkt + 12, qraw_len);
        size_t rp = 12 + qraw_len;
        static constexpr uint8_t kRr[14] = {
            0x00, 0x01,              // TYPE A
            0x80, 0x01,              // CLASS IN | cache-flush
            0x00, 0x00, 0x00, 0x3C,  // TTL 60s
            0x00, 0x04,              // RDLENGTH 4
            192, 168, 4, 1
        };
        std::memcpy(resp + rp, kRr, sizeof(kRr));
        rp += sizeof(kRr);

        if (ntohs(client.sin_port) != 5353 || (qclass & 0x8000u) != 0) {
            sendto(sock, resp, rp, 0, reinterpret_cast<struct sockaddr*>(&client), clen);
        }
        sendto(sock, resp, rp, 0, reinterpret_cast<struct sockaddr*>(&mcast_dst), sizeof(mcast_dst));
    }

    close(sock);
    g_mdns_task = nullptr;
    vTaskDelete(nullptr);
}

// ---------- Embedded HTTP Dashboard Server (:80) ----------
static esp_err_t http_302_redirect(httpd_req_t* req);

static esp_err_t http_index_handler(httpd_req_t* req) {
    char host[64] = {0};
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) == ESP_OK) {
        char* colon = std::strchr(host, ':');
        if (colon) *colon = '\0';
        if (host[0] != '\0' &&
            !eq_ci(host, "192.168.4.1") &&
            !eq_ci(host, "rg.local") &&
            !eq_ci(host, "roomguard.local") &&
            !eq_ci(host, "sao.local")) {
            return http_302_redirect(req);
        }
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, reinterpret_cast<const char*>(kWebIndexGz),
                           static_cast<ssize_t>(kWebIndexGzLen));
}

static esp_err_t http_state_handler(httpd_req_t* req) {
    static char copy[kStateJsonCap];
    size_t len = 0;
    if (g_json_mtx && xSemaphoreTake(g_json_mtx, pdMS_TO_TICKS(80)) == pdTRUE) {
        len = std::strlen(g_state_json);
        if (len >= sizeof(copy)) len = sizeof(copy) - 1;
        std::memcpy(copy, g_state_json, len);
        copy[len] = '\0';
        xSemaphoreGive(g_json_mtx);
    } else {
        std::strcpy(copy, "{}");
        len = 2;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, copy, static_cast<ssize_t>(len));
}

static esp_err_t http_cmd_handler(httpd_req_t* req) {
    char cmd[64] = {0};
    int rlen = req->content_len;
    if (rlen >= static_cast<int>(sizeof(cmd))) rlen = sizeof(cmd) - 1;
    if (rlen > 0) {
        const int got = httpd_req_recv(req, cmd, static_cast<size_t>(rlen));
        if (got > 0) cmd[got] = '\0';
    }
    // Strip trailing CR/LF
    size_t slen = std::strlen(cmd);
    while (slen > 0 && (cmd[slen - 1] == '\r' || cmd[slen - 1] == '\n' || cmd[slen - 1] == ' ')) {
        cmd[--slen] = '\0';
    }
    char resp[192] = "{\"type\":\"event\",\"cmd\":\"EMPTY\"}";
    if (slen > 0) {
        handle_command_str(cmd, resp, sizeof(resp), false);
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t http_apple_cna_handler(httpd_req_t* req) {
    static constexpr const char* kCnaBody =
        "<!doctype html><html><head><meta charset=\"utf-8\">"
        "<meta http-equiv=\"refresh\" content=\"0;url=http://192.168.4.1/\">"
        "<title>RoomGuard</title></head><body>"
        "<script>location.replace(\"http://192.168.4.1/\");</script>"
        "<a href=\"http://192.168.4.1/\">RoomGuard</a></body></html>";
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, kCnaBody, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t http_302_redirect(httpd_req_t* req) {
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, "Redirecting", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t http_404_redirect(httpd_req_t* req, httpd_err_code_t) {
    return http_302_redirect(req);
}

static void start_portal_services() {
    if (!g_httpd) {
        httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
        cfg.stack_size = 6144;
        cfg.max_uri_handlers = 12;
        cfg.max_open_sockets = 5;
        cfg.lru_purge_enable = true;
        if (httpd_start(&g_httpd, &cfg) == ESP_OK) {
            const httpd_uri_t u_root = {"/", HTTP_GET, http_index_handler, nullptr};
            const httpd_uri_t u_idx = {"/index.html", HTTP_GET, http_index_handler, nullptr};
            const httpd_uri_t u_state = {"/api/state", HTTP_GET, http_state_handler, nullptr};
            const httpd_uri_t u_cmd = {"/api/cmd", HTTP_POST, http_cmd_handler, nullptr};
            const httpd_uri_t u_cna1 = {"/hotspot-detect.html", HTTP_GET, http_apple_cna_handler, nullptr};
            const httpd_uri_t u_cna2 = {"/library/test/success.html", HTTP_GET, http_apple_cna_handler, nullptr};
            const httpd_uri_t u_and1 = {"/generate_204", HTTP_GET, http_302_redirect, nullptr};
            const httpd_uri_t u_and2 = {"/gen_204", HTTP_GET, http_302_redirect, nullptr};
            const httpd_uri_t u_win1 = {"/connecttest.txt", HTTP_GET, http_302_redirect, nullptr};
            const httpd_uri_t u_win2 = {"/ncsi.txt", HTTP_GET, http_302_redirect, nullptr};
            httpd_register_uri_handler(g_httpd, &u_root);
            httpd_register_uri_handler(g_httpd, &u_idx);
            httpd_register_uri_handler(g_httpd, &u_state);
            httpd_register_uri_handler(g_httpd, &u_cmd);
            httpd_register_uri_handler(g_httpd, &u_cna1);
            httpd_register_uri_handler(g_httpd, &u_cna2);
            httpd_register_uri_handler(g_httpd, &u_and1);
            httpd_register_uri_handler(g_httpd, &u_and2);
            httpd_register_uri_handler(g_httpd, &u_win1);
            httpd_register_uri_handler(g_httpd, &u_win2);
            httpd_register_err_handler(g_httpd, HTTPD_404_NOT_FOUND, http_404_redirect);
        }
    }
    if (!g_dns_task) {
        g_dns_running = true;
        xTaskCreate(captive_dns_task, "rg_dns", 3072, nullptr, 2, &g_dns_task);
    }
    if (!g_mdns_task) {
        g_dns_running = true;
        xTaskCreate(mdns_responder_task, "rg_mdns", 3072, nullptr, 2, &g_mdns_task);
    }
}

static void stop_portal_services() {
    g_dns_running = false;
    if (g_httpd) {
        httpd_stop(g_httpd);
        g_httpd = nullptr;
    }
}

// ---------- Radio Init & Dual-Band APSTA / STA Scheduler ----------
static void init_wifi_radio() {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    g_ap_netif = esp_netif_create_default_wifi_ap();
    if (g_ap_netif) {
        // RFC 8910 DHCP Option 114: advertise captive portal URI directly to iOS/Android.
        static char kCaptiveUri[] = "http://192.168.4.1/";
        esp_netif_dhcps_stop(g_ap_netif);
        const esp_err_t opt_err = esp_netif_dhcps_option(
            g_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI,
            kCaptiveUri, sizeof(kCaptiveUri));
        if (opt_err != ESP_OK) {
            ESP_LOGW(kTag, "DHCP Option 114 set failed: %d", static_cast<int>(opt_err));
        }
        esp_netif_dhcps_start(g_ap_netif);
    }
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, nullptr));

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    esp_wifi_get_mac(WIFI_IF_AP, g_own_ap_mac);
    esp_wifi_get_mac(WIFI_IF_STA, g_own_sta_mac);

    // Direct, self-explanatory hotspot name so iPhone users immediately see the URL.
    std::snprintf(g_ap_ssid, sizeof(g_ap_ssid), "RoomGuard-192.168.4.1");

    wifi_config_t ap_cfg = {};
    const size_t slen = std::strlen(g_ap_ssid);
    std::memcpy(ap_cfg.ap.ssid, g_ap_ssid, slen);
    ap_cfg.ap.ssid_len = static_cast<uint8_t>(slen);
    ap_cfg.ap.channel = kSoftApChannel;
    ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
    ap_cfg.ap.max_connection = 2;
    ap_cfg.ap.beacon_interval = 100;

    ESP_ERROR_CHECK(esp_wifi_set_mode(g_ap_enabled.load() ? WIFI_MODE_APSTA : WIFI_MODE_STA));
    if (g_ap_enabled.load()) {
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    }
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
#if RG_HAS_5GHZ
    esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
#endif

    wifi_promiscuous_filter_t filter = {};
    filter.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA;
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_filter(&filter));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_rx_cb(&wifi_sniffer_cb));
}

static void apply_ap_mode_if_dirty() {
    if (!g_ap_mode_dirty.exchange(false)) return;
    esp_wifi_set_promiscuous(false);
    if (g_ap_enabled.load()) {
        wifi_config_t ap_cfg = {};
        const size_t slen = std::strlen(g_ap_ssid);
        std::memcpy(ap_cfg.ap.ssid, g_ap_ssid, slen);
        ap_cfg.ap.ssid_len = static_cast<uint8_t>(slen);
        ap_cfg.ap.channel = kSoftApChannel;
        ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
        ap_cfg.ap.max_connection = 2;
        ap_cfg.ap.beacon_interval = 100;
        esp_wifi_set_mode(WIFI_MODE_APSTA);
        esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
#if RG_HAS_5GHZ
        esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
#endif
        start_portal_services();
    } else {
        stop_portal_services();
        esp_wifi_set_mode(WIFI_MODE_STA);
        g_ap_clients.store(0);
        for (size_t i = 0; i < kMaxTrackedClients; ++i) g_ap_client_used[i].store(false);
    }
    refresh_state_json(false, 0);
}

static void init_ble_passive() {
    if (nimble_port_init() != ESP_OK) {
        ESP_LOGW(kTag, "NimBLE init failed; continuing with Wi-Fi only");
        return;
    }
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set("RoomGuard");
    ble_gatts_count_cfg(kRgGattSvcs);
    ble_gatts_add_svcs(kRgGattSvcs);
    ble_hs_cfg.sync_cb = ble_on_sync;
    nimble_port_freertos_init(nimble_host_task);
}

static bool in_ap_grace_window() {
    return g_ap_enabled.load() &&
           static_cast<int32_t>(g_ap_stay_home_until_ms.load() - now_ms()) > 0;
}

static void wait_home_channel(uint32_t duration_ms) {
    const uint32_t end = now_ms() + duration_ms;
    while (static_cast<int32_t>(end - now_ms()) > 0) {
        poll_usb_commands();
        apply_ap_mode_if_dirty();
        if (g_paused.load() || g_engine.lock_target().active || g_ap_mode_dirty.load()) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(40));
    }
}

static void run_apsta_scan_slice(uint16_t ghz2_mask, uint32_t ghz5_mask,
                                 uint32_t passive_ms, uint32_t home_ms) {
    if (in_ap_grace_window() || g_paused.load() || g_ap_mode_dirty.load()) return;

    wifi_scan_config_t scan_cfg = {};
    scan_cfg.show_hidden = true;
    scan_cfg.scan_type = WIFI_SCAN_TYPE_PASSIVE;  // STRICTLY passive — zero Probe Requests
    scan_cfg.scan_time.passive = passive_ms;
    scan_cfg.home_chan_dwell_time = static_cast<uint8_t>(home_ms);
    scan_cfg.channel = 0;
#if RG_HAS_5GHZ
    scan_cfg.channel_bitmap.ghz_2_channels = ghz2_mask;
    scan_cfg.channel_bitmap.ghz_5_channels = ghz5_mask;
#else
    (void)ghz5_mask;
    scan_cfg.channel_bitmap.ghz_2_channels = ghz2_mask;
#endif

    esp_wifi_set_promiscuous(true);
    const esp_err_t err = esp_wifi_scan_start(&scan_cfg, true);
    esp_wifi_set_promiscuous(false);

    if (err != ESP_OK) {
        g_last_scan_err.store(static_cast<int32_t>(err));
        g_scan_errors.fetch_add(1);
        return;
    }

    uint16_t ap_num = 48;
    static wifi_ap_record_t recs[48];
    if (esp_wifi_scan_get_ap_records(&ap_num, recs) == ESP_OK && ap_num > 0) {
        const uint32_t t = now_ms();
        if (xSemaphoreTake(g_engine_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
            for (uint16_t i = 0; i < ap_num; ++i) {
                if (mac_eq_raw(recs[i].bssid, g_own_ap_mac) ||
                    mac_eq_raw(recs[i].bssid, g_own_sta_mac)) {
                    continue;
                }
                const rg::Band b = (recs[i].primary >= 36) ? rg::Band::Wifi5G : rg::Band::Wifi24G;
                g_engine.ingest_ap_scan(recs[i].bssid,
                                        reinterpret_cast<const char*>(recs[i].ssid),
                                        b, recs[i].primary, recs[i].rssi, t);
            }
            xSemaphoreGive(g_engine_mtx);
        }
    }
}

static void run_apsta_passive_scan(bool single_target, rg::Band lock_band, uint8_t lock_ch,
                                   uint32_t passive_ms, uint32_t home_ms) {
    if (single_target) {
        g_cur_band.store(static_cast<uint8_t>(lock_band));
        g_cur_channel.store(lock_ch);
#if RG_HAS_5GHZ
        if (lock_band == rg::Band::Wifi5G) {
            run_apsta_scan_slice(1u, CHANNEL_TO_BIT(lock_ch), passive_ms, home_ms);
        } else {
            run_apsta_scan_slice(CHANNEL_TO_BIT(lock_ch), 1u, passive_ms, home_ms);
        }
#else
        run_apsta_scan_slice(CHANNEL_TO_BIT(lock_ch), 0u, passive_ms, home_ms);
#endif
    } else {
        // Gentle AP-first sliced scan: short off-channel slices separated by home-channel rests
        // so phones can always reconnect, load the captive portal, and send UNLOCK promptly.
        run_apsta_scan_slice(0x3FFEu, 1u, passive_ms, home_ms);
        wait_home_channel(420);
#if RG_HAS_5GHZ
        if (!g_engine.lock_target().active && !g_paused.load()) {
            run_apsta_scan_slice(1u, 0x000001FEu, passive_ms, home_ms);  // 5G UNII-1 ch 36–64
            wait_home_channel(420);
        }
        if (!g_engine.lock_target().active && !g_paused.load()) {
            run_apsta_scan_slice(1u, 0x03E00000u, passive_ms, home_ms);  // 5G UNII-3 ch 149–165
            wait_home_channel(420);
        }
#endif
    }
}

static void hop_wifi_band_sta(rg::Band band, const uint8_t* channels, size_t count, uint32_t dwell_ms) {
#if RG_HAS_5GHZ
    const wifi_band_mode_t bm = (band == rg::Band::Wifi5G)
                                    ? WIFI_BAND_MODE_5G_ONLY
                                    : WIFI_BAND_MODE_2G_ONLY;
    esp_wifi_set_band_mode(bm);
#endif
    g_cur_band.store(static_cast<uint8_t>(band));
    if (esp_wifi_set_promiscuous(true) != ESP_OK) return;
    for (size_t i = 0; i < count; ++i) {
        poll_usb_commands();
        if (g_paused.load() || g_engine.lock_target().active || g_ap_mode_dirty.load()) break;
        const uint8_t ch = channels[i];
        g_cur_channel.store(ch);
        if (esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE) != ESP_OK) continue;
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
        while (g_lock_update_seq.load() == seq_start) {
            poll_usb_commands();
            apply_ap_mode_if_dirty();
            if (!g_engine.lock_target().active) break;
            emit_lock_json();
            vTaskDelay(pdMS_TO_TICKS(150));
        }
        ble_stop_passive();
        return;
    }

    if (g_ap_enabled.load()) {
        while (g_lock_update_seq.load() == seq_start) {
            poll_usb_commands();
            apply_ap_mode_if_dirty();
            if (!g_engine.lock_target().active) break;
            if (!g_ap_enabled.load()) break;
            if (in_ap_grace_window()) {
                vTaskDelay(pdMS_TO_TICKS(60));
                continue;
            }
            run_apsta_passive_scan(true, lt.band, lt.channel, 85, 55);
            emit_lock_json();
            // Guarantee generous CH 6 home-channel window so POST /api/cmd UNLOCK lands immediately.
            for (int i = 0; i < 6; ++i) {
                poll_usb_commands();
                if (g_lock_update_seq.load() != seq_start || !g_engine.lock_target().active) break;
                vTaskDelay(pdMS_TO_TICKS(37));
            }
        }
        return;
    }

#if RG_HAS_5GHZ
    esp_wifi_set_band_mode(lt.band == rg::Band::Wifi5G
                               ? WIFI_BAND_MODE_5G_ONLY
                               : WIFI_BAND_MODE_2G_ONLY);
#endif
    g_cur_band.store(static_cast<uint8_t>(lt.band));
    g_cur_channel.store(lt.channel);
    esp_wifi_set_channel(lt.channel, WIFI_SECOND_CHAN_NONE);
    esp_wifi_set_promiscuous(true);

    while (g_lock_update_seq.load() == seq_start) {
        poll_usb_commands();
        apply_ap_mode_if_dirty();
        if (!g_engine.lock_target().active || g_ap_enabled.load()) break;
        emit_lock_json();
        vTaskDelay(pdMS_TO_TICKS(125));
    }
    esp_wifi_set_promiscuous(false);
}

extern "C" void app_main(void) {
    esp_log_level_set("*", ESP_LOG_WARN);
    esp_log_level_set(kTag, ESP_LOG_INFO);

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    for (size_t i = 0; i < kMaxTrackedClients; ++i) g_ap_client_used[i].store(false);

    usb_serial_jtag_driver_config_t usb_cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    usb_cfg.rx_buffer_size = 256;
    usb_cfg.tx_buffer_size = 256;
    usb_serial_jtag_driver_install(&usb_cfg);

    g_engine_mtx = xSemaphoreCreateMutex();
    g_json_mtx = xSemaphoreCreateMutex();
    g_rx_queue = xQueueCreate(kRxQueueDepth, sizeof(RxEvent));
    g_cmd_queue = xQueueCreate(8, 64);

    g_led.init(RG_LED_GPIO);
    xTaskCreate(led_task, "rg_led", 2560, nullptr, 3, nullptr);
    xTaskCreate(button_task, "rg_btn", 2048, nullptr, 3, nullptr);
    xTaskCreate(analyzer_task, "rg_analyze", 4096, nullptr, 5, nullptr);

    init_wifi_radio();
    init_ble_passive();
    refresh_state_json(false, 0);
    if (g_ap_enabled.load()) {
        start_portal_services();
        // Give auto-reconnecting phones 5s of uninterrupted SoftAP CH 6 on boot.
        g_ap_stay_home_until_ms.store(now_ms() + 5000u);
    }

    std::printf(
        "{\"type\":\"boot\",\"app\":\"RoomGuard\",\"ver\":\"%s\",\"board\":\"%s\","
        "\"has5g\":%s,\"ap_on\":%s,\"ap_ssid\":\"%s\",\"ble_gatt\":true,"
        "\"led_gpio\":%d,\"btn_gpio\":%d,\"passive\":true}\n",
        RG_FW_VERSION,
        RG_BOARD_NAME,
        RG_HAS_5GHZ ? "true" : "false",
        g_ap_enabled.load() ? "true" : "false",
        g_ap_ssid,
        RG_LED_GPIO,
        RG_BTN_GPIO);
    std::fflush(stdout);

    vTaskDelay(pdMS_TO_TICKS(300));

    while (true) {
        poll_usb_commands();
        apply_ap_mode_if_dirty();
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

        if (g_ap_enabled.load()) {
            run_apsta_passive_scan(false, rg::Band::Wifi24G, 0, 45, 55);
        } else {
            hop_wifi_band_sta(rg::Band::Wifi24G, kChannels24G, sizeof(kChannels24G), 80);
#if RG_HAS_5GHZ
            if (!g_paused.load() && !g_engine.lock_target().active && !g_ap_mode_dirty.load()) {
                hop_wifi_band_sta(rg::Band::Wifi5G, kChannels5G, sizeof(kChannels5G), 80);
            }
#endif
        }

        if (!g_paused.load() && !g_engine.lock_target().active && !g_ap_mode_dirty.load()) {
            ble_start_passive(750);
            const uint32_t end = now_ms() + 780u;
            while (now_ms() < end && !g_paused.load() &&
                   !g_engine.lock_target().active && !g_ap_mode_dirty.load()) {
                poll_usb_commands();
                vTaskDelay(pdMS_TO_TICKS(40));
            }
            ble_stop_passive();
        }

        if (!g_engine.lock_target().active) {
            refresh_state_json(true, 1200);
            if (g_ap_enabled.load()) {
                wait_home_channel(850);
            }
        }
    }
}
