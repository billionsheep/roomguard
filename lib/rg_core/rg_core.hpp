#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace rg {

enum class Band : uint8_t {
    Wifi24G = 0,
    Wifi5G = 1,
    Ble = 2,
};

enum class VendorCategory : uint8_t {
    Unknown = 0,
    CameraMaker = 1,
    IoTModule = 2,
    RouterInfra = 3,
    PersonalPhonePC = 4,
};

enum class BleKind : uint8_t {
    None = 0,
    AppleContinuitySafe = 1,
    AppleFindMyNearby = 2,
    AppleFindMySeparated = 3,
    TileTracker = 4,
    SamsungSmartTag = 5,
    GoogleFindMy = 6,
    GenericBle = 7,
};

enum class RiskTier : uint8_t {
    Background = 0,
    Review = 1,
    Alert = 2,
};

enum class LedMode : uint8_t {
    ScanCyan = 0,
    ClearGreen = 1,
    ReviewAmber = 2,
    AlertRed = 3,
    FinderLock = 4,
};

constexpr size_t kMaxDevices = 96;
constexpr size_t kMaxSsidLen = 32;

// Reason bitmask exported in telemetry so UI renders clear human labels.
constexpr uint16_t kReasonCameraOui = 1u << 0;
constexpr uint16_t kReasonIoTOui = 1u << 1;
constexpr uint16_t kReasonHiddenSsid = 1u << 2;
constexpr uint16_t kReasonCameraSsid = 1u << 3;
constexpr uint16_t kReasonUplinkStream = 1u << 4;
constexpr uint16_t kReasonUplinkMedium = 1u << 5;
constexpr uint16_t kReasonNearField = 1u << 6;
constexpr uint16_t kReasonBleTracker = 1u << 7;
constexpr uint16_t kReasonPersistent = 1u << 8;
constexpr uint16_t kReasonMotionSpike = 1u << 9;

struct OuiInfo {
    const char* vendor;
    VendorCategory category;
};

struct ParsedWifiFrame {
    bool valid = false;
    bool is_ap = false;
    bool hidden_ssid = false;
    bool has_ssid = false;
    bool is_uplink = false;
    bool is_downlink = false;
    uint8_t frame_type = 0;    // 0 = Mgmt, 1 = Ctrl, 2 = Data
    uint8_t frame_subtype = 0;
    uint8_t src_mac[6] = {0};
    uint32_t uplink_bytes = 0;
    uint32_t downlink_bytes = 0;
    char ssid[kMaxSsidLen + 1] = {0};
};

struct ParsedBleAdv {
    bool valid = false;
    BleKind kind = BleKind::None;
};

struct DeviceEntry {
    bool used = false;
    bool trusted = false;
    bool is_ap = false;
    bool hidden_ssid = false;
    bool camera_ssid = false;
    uint8_t mac[6] = {0};
    uint32_t short_id = 0;
    Band band = Band::Wifi24G;
    uint8_t channel = 0;
    int8_t last_rssi = -100;
    int8_t peak_rssi = -100;
    float ema_rssi = -100.0f;
    uint32_t first_seen_ms = 0;
    uint32_t last_seen_ms = 0;
    uint32_t last_cycle_seen = 0;
    uint32_t seen_cycles = 0;
    uint32_t pkt_count = 0;
    uint32_t uplink_window_bytes = 0;
    uint32_t downlink_window_bytes = 0;
    uint32_t window_start_ms = 0;
    uint32_t uplink_bps = 0;
    uint32_t downlink_bps = 0;
    float baseline_uplink_bps = 0.0f;
    float spike_ratio = 1.0f;
    BleKind ble_kind = BleKind::None;
    VendorCategory vendor_cat = VendorCategory::Unknown;
    const char* vendor = "Unknown";
    char ssid[kMaxSsidLen + 1] = {0};
    uint8_t risk_score = 0;
    RiskTier risk_tier = RiskTier::Background;
    uint16_t reasons = 0;
};

struct EngineStats {
    uint32_t total_wifi_24g_frames = 0;
    uint32_t total_wifi_5g_frames = 0;
    uint32_t total_ble_advs = 0;
    uint32_t active_devices = 0;
    uint32_t active_24g = 0;
    uint32_t active_5g = 0;
    uint32_t active_ble = 0;
    uint32_t review_count = 0;
    uint32_t alert_count = 0;
    uint32_t trusted_count = 0;
    uint32_t cycle = 0;
};

struct LockTarget {
    bool active = false;
    uint32_t short_id = 0;
    Band band = Band::Wifi24G;
    uint8_t channel = 0;
    uint8_t mac[6] = {0};
};

// Pure stateless helpers (safe for ESP32-C5 raw Frame Control parsing)
ParsedWifiFrame parse_wifi_mpdu(const uint8_t* payload, size_t cap_len, uint32_t sig_len);
ParsedBleAdv parse_ble_adv(const uint8_t* adv, size_t len);
OuiInfo lookup_oui(const uint8_t mac[6]);
bool is_camera_ssid(const char* ssid);
uint32_t hash_mac_id(const uint8_t mac[6], Band band);
uint8_t rssi_to_proximity(float ema_rssi);
const char* band_name(Band b);
const char* vendor_cat_name(VendorCategory c);
const char* ble_kind_name(BleKind k);
const char* risk_tier_name(RiskTier t);

class RadarEngine {
public:
    RadarEngine();

    void reset();
    void begin_cycle();
    void ingest_wifi(const uint8_t* payload, size_t cap_len, uint32_t sig_len,
                     Band band, uint8_t channel, int8_t rssi, uint32_t now_ms);
    void ingest_ap_scan(const uint8_t bssid[6], const char* ssid,
                        Band band, uint8_t channel, int8_t rssi, uint32_t now_ms);
    void ingest_ble(const uint8_t mac[6], const uint8_t* adv, size_t len,
                    int8_t rssi, uint32_t now_ms);
    void tick(uint32_t now_ms, uint32_t window_ms = 1000);
    void tick_device(uint32_t short_id, uint32_t now_ms, uint32_t window_ms = 1000);

    size_t trust_nearby(uint32_t now_ms, int8_t min_rssi = -48);
    void clear_trust();

    bool lock_strongest_suspect(uint32_t now_ms);
    bool lock_by_id(uint32_t short_id);
    void unlock();
    LockTarget lock_target() const { return lock_; }
    const DeviceEntry* locked_entry() const;

    LedMode recommended_led_mode() const;
    EngineStats stats(uint32_t now_ms, uint32_t active_ttl_ms = 60000) const;
    size_t get_top_devices(const DeviceEntry** out, size_t max_out,
                           uint32_t now_ms, uint32_t active_ttl_ms = 60000) const;
    const DeviceEntry* find_by_id(uint32_t short_id) const;

private:
    DeviceEntry* find_or_alloc(const uint8_t mac[6], Band band, uint32_t now_ms);
    void update_rssi(DeviceEntry& d, int8_t rssi, uint32_t now_ms);
    void recompute_score(DeviceEntry& d, uint32_t now_ms);
    void roll_window(DeviceEntry& d, uint32_t now_ms, uint32_t window_ms);

    std::array<DeviceEntry, kMaxDevices> devices_;
    uint32_t cycle_ = 0;
    uint32_t wifi_24g_frames_ = 0;
    uint32_t wifi_5g_frames_ = 0;
    uint32_t ble_advs_ = 0;
    LockTarget lock_{};
};

}  // namespace rg
