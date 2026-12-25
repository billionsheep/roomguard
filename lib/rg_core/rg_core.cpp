#include "rg_core.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace rg {

namespace {

struct OuiRule {
    uint8_t b0;
    uint8_t b1;
    uint8_t b2;
    const char* vendor;
    VendorCategory category;
};

// Compact, curated OUI database covering common IP-cam makers, IoT modules,
// routers, and consumer devices. Easily extended via community PRs.
constexpr OuiRule kOuiTable[] = {
    // Camera / security makers
    {0x24, 0x0F, 0x9B, "Hikvision", VendorCategory::CameraMaker},
    {0x44, 0x19, 0xB6, "Hikvision", VendorCategory::CameraMaker},
    {0x4C, 0xBD, 0x8F, "Hikvision", VendorCategory::CameraMaker},
    {0xC0, 0x56, 0xE3, "Hikvision", VendorCategory::CameraMaker},
    {0x3C, 0xEF, 0x8C, "Dahua", VendorCategory::CameraMaker},
    {0xA0, 0xBD, 0x1D, "Dahua", VendorCategory::CameraMaker},
    {0xE0, 0x50, 0x8B, "Dahua", VendorCategory::CameraMaker},
    {0xEC, 0x71, 0xDB, "Reolink", VendorCategory::CameraMaker},
    {0x2C, 0xAA, 0x8E, "Wyze", VendorCategory::CameraMaker},
    {0xD0, 0x3F, 0x27, "Wyze", VendorCategory::CameraMaker},
    {0x00, 0x12, 0x17, "Anyka/IPC", VendorCategory::CameraMaker},
    {0x48, 0xEA, 0x63, "Uniview", VendorCategory::CameraMaker},
    {0x6C, 0xF1, 0x7E, "EZVIZ/IPC", VendorCategory::CameraMaker},
    {0x14, 0xA7, 0x8B, "IMOU/IPC", VendorCategory::CameraMaker},
    {0x08, 0xA1, 0x89, "Axis/IPC", VendorCategory::CameraMaker},
    {0x00, 0x40, 0x8C, "Axis/IPC", VendorCategory::CameraMaker},

    // Common IoT / camera SoC modules
    {0x10, 0xD5, 0x61, "Tuya", VendorCategory::IoTModule},
    {0x18, 0x69, 0xD8, "Tuya", VendorCategory::IoTModule},
    {0x50, 0x8A, 0x06, "Tuya", VendorCategory::IoTModule},
    {0x68, 0x57, 0x2D, "Tuya", VendorCategory::IoTModule},
    {0x7C, 0xF6, 0x66, "Tuya", VendorCategory::IoTModule},
    {0xD8, 0x1F, 0x12, "Tuya", VendorCategory::IoTModule},
    {0x24, 0x0A, 0xC4, "Espressif", VendorCategory::IoTModule},
    {0x30, 0xAE, 0xA4, "Espressif", VendorCategory::IoTModule},
    {0x7C, 0xDF, 0xA1, "Espressif", VendorCategory::IoTModule},
    {0x84, 0xF3, 0xEB, "Espressif", VendorCategory::IoTModule},
    {0xA4, 0xCF, 0x12, "Espressif", VendorCategory::IoTModule},
    {0xDC, 0xDA, 0x0C, "Espressif", VendorCategory::IoTModule},
    {0x48, 0x27, 0xE2, "Espressif", VendorCategory::IoTModule},
    {0xD8, 0xD6, 0x68, "Beken/IoT", VendorCategory::IoTModule},
    {0x00, 0xE0, 0x4C, "Realtek", VendorCategory::PersonalPhonePC},
    {0xB0, 0xF8, 0x93, "MXCHIP/IoT", VendorCategory::IoTModule},

    // Routers / infrastructure
    {0x50, 0xC7, 0xBF, "TP-Link", VendorCategory::RouterInfra},
    {0x60, 0x32, 0xB1, "TP-Link", VendorCategory::RouterInfra},
    {0xB0, 0xBE, 0x76, "TP-Link", VendorCategory::RouterInfra},
    {0xE8, 0x48, 0xB8, "TP-Link", VendorCategory::RouterInfra},
    {0x04, 0xD9, 0xF5, "ASUS", VendorCategory::RouterInfra},
    {0x18, 0xD6, 0xC7, "Netgear", VendorCategory::RouterInfra},
    {0x28, 0x87, 0xBA, "TP-Link", VendorCategory::RouterInfra},
    {0x78, 0x8A, 0x20, "Ubiquiti", VendorCategory::RouterInfra},
    {0x64, 0x09, 0x80, "Xiaomi", VendorCategory::RouterInfra},
    {0xD4, 0x35, 0x38, "Huawei", VendorCategory::RouterInfra},

    // Personal phones / laptops
    {0x00, 0x1C, 0xB3, "Apple", VendorCategory::PersonalPhonePC},
    {0x3C, 0x22, 0xFB, "Apple", VendorCategory::PersonalPhonePC},
    {0xA4, 0x83, 0xE7, "Apple", VendorCategory::PersonalPhonePC},
    {0xF0, 0x18, 0x98, "Apple", VendorCategory::PersonalPhonePC},
    {0x34, 0x14, 0x5F, "Samsung", VendorCategory::PersonalPhonePC},
    {0xBC, 0x14, 0x85, "Samsung", VendorCategory::PersonalPhonePC},
};

constexpr const char* kCameraKeywords[] = {
    "IPC", "V380", "HIDVCAM", "LOOKCAM", "JXLCAM", "YCC365",
    "CAM-", "CAM_", "NVR", "TUYA", "IPCAM", "DVR", "HDWIFI",
    "BWC", "MV", "CARE-AP", "CLOUDCAM", "GW_AP",
};

inline bool is_multicast(const uint8_t mac[6]) {
    return (mac[0] & 0x01u) != 0;
}

inline bool is_zero_mac(const uint8_t mac[6]) {
    return (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) == 0;
}

inline void copy_mac(uint8_t dst[6], const uint8_t src[6]) {
    std::memcpy(dst, src, 6);
}

inline bool eq_mac(const uint8_t a[6], const uint8_t b[6]) {
    return std::memcmp(a, b, 6) == 0;
}

inline void sanitize_ascii(const uint8_t* src, size_t n, char* dst, size_t dst_size) {
    size_t out = 0;
    for (size_t i = 0; i < n && out + 1 < dst_size; ++i) {
        const uint8_t c = src[i];
        if (c >= 0x20 && c <= 0x7E) {
            dst[out++] = static_cast<char>(c);
        } else if (c != 0x00) {
            dst[out++] = '?';
        }
    }
    dst[out] = '\0';
}

inline bool contains_ci(const char* haystack, const char* needle) {
    if (!haystack || !needle || needle[0] == '\0') return false;
    const size_t nlen = std::strlen(needle);
    for (size_t i = 0; haystack[i] != '\0'; ++i) {
        size_t j = 0;
        while (j < nlen && haystack[i + j] != '\0') {
            const unsigned char a = static_cast<unsigned char>(haystack[i + j]);
            const unsigned char b = static_cast<unsigned char>(needle[j]);
            if (std::toupper(a) != std::toupper(b)) break;
            ++j;
        }
        if (j == nlen) return true;
    }
    return false;
}

}  // namespace

uint32_t hash_mac_id(const uint8_t mac[6], Band band) {
    uint32_t h = 2166136261u;
    h ^= static_cast<uint8_t>(band);
    h *= 16777619u;
    for (size_t i = 0; i < 6; ++i) {
        h ^= mac[i];
        h *= 16777619u;
    }
    return h ? h : 1u;
}

OuiInfo lookup_oui(const uint8_t mac[6]) {
    for (const auto& rule : kOuiTable) {
        if (mac[0] == rule.b0 && mac[1] == rule.b1 && mac[2] == rule.b2) {
            return {rule.vendor, rule.category};
        }
    }
    if ((mac[0] & 0x02u) != 0) {
        return {"Randomized", VendorCategory::Unknown};
    }
    return {"Unknown", VendorCategory::Unknown};
}

bool is_camera_ssid(const char* ssid) {
    if (!ssid || ssid[0] == '\0') return false;
    for (const char* kw : kCameraKeywords) {
        if (std::strcmp(kw, "MV") == 0) {
            // Avoid matching generic "MVM" words; match "MV" followed by digit or separator.
            if (std::toupper(static_cast<unsigned char>(ssid[0])) == 'M' &&
                std::toupper(static_cast<unsigned char>(ssid[1])) == 'V' &&
                (std::isdigit(static_cast<unsigned char>(ssid[2])) || ssid[2] == '-' || ssid[2] == '_')) {
                return true;
            }
            continue;
        }
        if (contains_ci(ssid, kw)) return true;
    }
    return false;
}

uint8_t rssi_to_proximity(float ema_rssi) {
    if (ema_rssi <= -85.0f) return 0;
    if (ema_rssi >= -30.0f) return 100;
    const float norm = (ema_rssi + 85.0f) / 55.0f;
    return static_cast<uint8_t>(std::lround(norm * 100.0f));
}

const char* band_name(Band b) {
    switch (b) {
        case Band::Wifi24G: return "2.4G";
        case Band::Wifi5G:  return "5G";
        case Band::Ble:     return "BLE";
    }
    return "?";
}

const char* vendor_cat_name(VendorCategory c) {
    switch (c) {
        case VendorCategory::CameraMaker:     return "camera";
        case VendorCategory::IoTModule:       return "iot";
        case VendorCategory::RouterInfra:     return "router";
        case VendorCategory::PersonalPhonePC: return "personal";
        default:                              return "unknown";
    }
}

const char* ble_kind_name(BleKind k) {
    switch (k) {
        case BleKind::AppleContinuitySafe:  return "apple_safe";
        case BleKind::AppleFindMyNearby:    return "airtag_nearby";
        case BleKind::AppleFindMySeparated: return "airtag_sep";
        case BleKind::TileTracker:          return "tile";
        case BleKind::SamsungSmartTag:      return "smarttag";
        case BleKind::GoogleFindMy:         return "google_fmd";
        case BleKind::GenericBle:           return "ble";
        default:                            return "none";
    }
}

const char* risk_tier_name(RiskTier t) {
    switch (t) {
        case RiskTier::Alert:  return "alert";
        case RiskTier::Review: return "review";
        default:               return "background";
    }
}

ParsedWifiFrame parse_wifi_mpdu(const uint8_t* payload, size_t cap_len, uint32_t sig_len) {
    ParsedWifiFrame out;
    if (!payload || cap_len < 24) return out;

    // Parse raw 802.11 Frame Control bits directly (ESP32-C5 IDF quirk-safe).
    const uint8_t fc0 = payload[0];
    const uint8_t fc1 = payload[1];
    out.frame_type = (fc0 >> 2) & 0x03u;
    out.frame_subtype = (fc0 >> 4) & 0x0Fu;
    const bool to_ds = (fc1 & 0x01u) != 0;
    const bool from_ds = (fc1 & 0x02u) != 0;

    const uint8_t* addr1 = payload + 4;
    const uint8_t* addr2 = payload + 10;

    const uint32_t wire_len = sig_len >= cap_len ? sig_len : static_cast<uint32_t>(cap_len);

    if (out.frame_type == 0) {  // Management
        if (is_zero_mac(addr2) || is_multicast(addr2)) return out;
        copy_mac(out.src_mac, addr2);
        out.valid = true;

        if (out.frame_subtype == 0x08 || out.frame_subtype == 0x05) {
            // Beacon or Probe Response: 24-byte header + 12-byte fixed params.
            out.is_ap = true;
            if (cap_len > 36) {
                size_t pos = 36;
                while (pos + 2 <= cap_len) {
                    const uint8_t tag = payload[pos];
                    const uint8_t tlen = payload[pos + 1];
                    pos += 2;
                    if (pos + tlen > cap_len) break;
                    if (tag == 0) {
                        out.has_ssid = true;
                        bool all_zero = true;
                        for (size_t k = 0; k < tlen; ++k) {
                            if (payload[pos + k] != 0) {
                                all_zero = false;
                                break;
                            }
                        }
                        if (tlen == 0 || all_zero) {
                            out.hidden_ssid = true;
                            out.ssid[0] = '\0';
                        } else {
                            sanitize_ascii(payload + pos, tlen, out.ssid, sizeof(out.ssid));
                        }
                        break;
                    }
                    pos += tlen;
                }
            }
        }
        return out;
    }

    if (out.frame_type == 2) {  // Data
        if (to_ds && !from_ds) {
            // STA -> AP uplink (strong signal for streaming cameras)
            if (is_zero_mac(addr2) || is_multicast(addr2)) return out;
            copy_mac(out.src_mac, addr2);
            out.is_uplink = true;
            out.uplink_bytes = wire_len;
            out.valid = true;
        } else if (!to_ds && from_ds) {
            // AP -> STA downlink
            if (is_zero_mac(addr1) || is_multicast(addr1)) return out;
            copy_mac(out.src_mac, addr1);
            out.is_downlink = true;
            out.downlink_bytes = wire_len;
            out.valid = true;
        } else if (!to_ds && !from_ds) {
            // Direct STA -> STA / ad-hoc
            if (is_zero_mac(addr2) || is_multicast(addr2)) return out;
            copy_mac(out.src_mac, addr2);
            out.is_uplink = true;
            out.uplink_bytes = wire_len;
            out.valid = true;
        }
    }

    return out;
}

ParsedBleAdv parse_ble_adv(const uint8_t* adv, size_t len) {
    ParsedBleAdv out;
    if (!adv || len == 0) return out;
    out.valid = true;
    out.kind = BleKind::GenericBle;

    size_t pos = 0;
    while (pos < len) {
        const uint8_t flen = adv[pos++];
        if (flen == 0) break;
        if (pos + flen > len) break;
        const uint8_t ftype = adv[pos];
        const uint8_t* data = adv + pos + 1;
        const size_t dlen = flen - 1;
        pos += flen;

        // Manufacturer Specific Data (0xFF)
        if (ftype == 0xFF && dlen >= 3) {
            const uint16_t company = static_cast<uint16_t>(data[0]) |
                                     (static_cast<uint16_t>(data[1]) << 8);
            if (company == 0x004C) {  // Apple Inc.
                const uint8_t msg_type = data[2];
                if (msg_type == 0x12) {  // Find My / Offline Finding
                    const uint8_t plen = (dlen >= 4) ? data[3] : 0;
                    if (plen >= 0x19 && dlen >= 27) {
                        out.kind = BleKind::AppleFindMySeparated;
                    } else {
                        out.kind = BleKind::AppleFindMyNearby;
                    }
                    return out;
                }
                if (msg_type == 0x10 || msg_type == 0x07 || msg_type == 0x09 ||
                    msg_type == 0x0C || msg_type == 0x05 || msg_type == 0x0F) {
                    out.kind = BleKind::AppleContinuitySafe;
                }
            }
        }

        // Complete/Incomplete 16-bit Service UUIDs (0x02, 0x03)
        if ((ftype == 0x02 || ftype == 0x03) && dlen >= 2) {
            for (size_t i = 0; i + 1 < dlen; i += 2) {
                const uint16_t uuid = static_cast<uint16_t>(data[i]) |
                                      (static_cast<uint16_t>(data[i + 1]) << 8);
                if (uuid == 0xFEED || uuid == 0xFEEC) {
                    out.kind = BleKind::TileTracker;
                    return out;
                }
                if (uuid == 0xFD5A) {
                    out.kind = BleKind::SamsungSmartTag;
                    return out;
                }
                if (uuid == 0xFE2C) {
                    out.kind = BleKind::GoogleFindMy;
                    return out;
                }
            }
        }

        // Service Data - 16-bit UUID (0x16)
        if (ftype == 0x16 && dlen >= 2) {
            const uint16_t uuid = static_cast<uint16_t>(data[0]) |
                                  (static_cast<uint16_t>(data[1]) << 8);
            if (uuid == 0xFEED || uuid == 0xFEEC) {
                out.kind = BleKind::TileTracker;
                return out;
            }
            if (uuid == 0xFD5A) {
                out.kind = BleKind::SamsungSmartTag;
                return out;
            }
            if (uuid == 0xFE2C) {
                out.kind = BleKind::GoogleFindMy;
                return out;
            }
            if (uuid == 0xFEAA && dlen >= 3 && (data[2] == 0x40 || data[2] == 0x41)) {
                out.kind = BleKind::GoogleFindMy;
                return out;
            }
        }
    }

    return out;
}

RadarEngine::RadarEngine() {
    reset();
}

void RadarEngine::reset() {
    for (auto& d : devices_) d = DeviceEntry{};
    cycle_ = 0;
    wifi_24g_frames_ = 0;
    wifi_5g_frames_ = 0;
    ble_advs_ = 0;
    lock_ = LockTarget{};
}

void RadarEngine::begin_cycle() {
    ++cycle_;
}

DeviceEntry* RadarEngine::find_or_alloc(const uint8_t mac[6], Band band, uint32_t now_ms) {
    int free_idx = -1;
    int oldest_idx = 0;
    uint32_t oldest_ms = UINT32_MAX;
    uint8_t oldest_score = 255;

    for (size_t i = 0; i < devices_.size(); ++i) {
        auto& d = devices_[i];
        if (!d.used) {
            if (free_idx < 0) free_idx = static_cast<int>(i);
            continue;
        }
        if (d.band == band && eq_mac(d.mac, mac)) {
            return &d;
        }
        // Prefer evicting lowest-risk oldest entry when full (never evict locked target).
        const bool is_locked = lock_.active && d.short_id == lock_.short_id;
        if (!is_locked) {
            if (d.risk_score < oldest_score ||
                (d.risk_score == oldest_score && d.last_seen_ms < oldest_ms)) {
                oldest_score = d.risk_score;
                oldest_ms = d.last_seen_ms;
                oldest_idx = static_cast<int>(i);
            }
        }
    }

    const int idx = (free_idx >= 0) ? free_idx : oldest_idx;
    DeviceEntry& d = devices_[idx];
    d = DeviceEntry{};
    d.used = true;
    d.band = band;
    copy_mac(d.mac, mac);
    d.short_id = hash_mac_id(mac, band);
    d.first_seen_ms = now_ms;
    d.last_seen_ms = now_ms;
    d.window_start_ms = now_ms;
    const OuiInfo info = lookup_oui(mac);
    d.vendor = info.vendor;
    d.vendor_cat = info.category;
    return &d;
}

void RadarEngine::update_rssi(DeviceEntry& d, int8_t rssi, uint32_t now_ms) {
    if (d.pkt_count == 0) {
        d.ema_rssi = static_cast<float>(rssi);
        d.peak_rssi = rssi;
    } else {
        d.ema_rssi = d.ema_rssi * 0.7f + static_cast<float>(rssi) * 0.3f;
        if (rssi > d.peak_rssi) d.peak_rssi = rssi;
    }
    d.last_rssi = rssi;
    d.last_seen_ms = now_ms;
    d.pkt_count++;
    if (d.last_cycle_seen != cycle_) {
        d.last_cycle_seen = cycle_;
        d.seen_cycles++;
    }
}

void RadarEngine::ingest_wifi(const uint8_t* payload, size_t cap_len, uint32_t sig_len,
                              Band band, uint8_t channel, int8_t rssi, uint32_t now_ms) {
    if (band == Band::Wifi24G) {
        wifi_24g_frames_++;
    } else if (band == Band::Wifi5G) {
        wifi_5g_frames_++;
    }

    const ParsedWifiFrame f = parse_wifi_mpdu(payload, cap_len, sig_len);
    if (!f.valid) return;

    DeviceEntry* d = find_or_alloc(f.src_mac, band, now_ms);
    if (!d) return;

    d->channel = channel;
    if (f.is_ap) d->is_ap = true;
    if (f.has_ssid) {
        if (f.hidden_ssid) {
            d->hidden_ssid = true;
        } else if (f.ssid[0] != '\0') {
            std::strncpy(d->ssid, f.ssid, kMaxSsidLen);
            d->ssid[kMaxSsidLen] = '\0';
            d->hidden_ssid = false;
            d->camera_ssid = is_camera_ssid(d->ssid);
        }
    }
    if (f.is_uplink) {
        d->uplink_window_bytes += f.uplink_bytes;
    }
    if (f.is_downlink) {
        d->downlink_window_bytes += f.downlink_bytes;
    }
    update_rssi(*d, rssi, now_ms);
    recompute_score(*d, now_ms);
}

void RadarEngine::ingest_ble(const uint8_t mac[6], const uint8_t* adv, size_t len,
                             int8_t rssi, uint32_t now_ms) {
    ble_advs_++;
    if (!mac || is_zero_mac(mac)) return;
    const ParsedBleAdv parsed = parse_ble_adv(adv, len);
    if (!parsed.valid) return;

    DeviceEntry* d = find_or_alloc(mac, Band::Ble, now_ms);
    if (!d) return;

    // Preserve strongest tracker classification for a rotating/multi-PDU tag.
    if (parsed.kind == BleKind::AppleFindMySeparated ||
        parsed.kind == BleKind::TileTracker ||
        parsed.kind == BleKind::SamsungSmartTag ||
        parsed.kind == BleKind::GoogleFindMy ||
        (parsed.kind == BleKind::AppleFindMyNearby && d->ble_kind != BleKind::AppleFindMySeparated) ||
        d->ble_kind == BleKind::None ||
        d->ble_kind == BleKind::GenericBle) {
        d->ble_kind = parsed.kind;
    }
    if (parsed.kind == BleKind::AppleContinuitySafe ||
        parsed.kind == BleKind::AppleFindMyNearby ||
        parsed.kind == BleKind::AppleFindMySeparated) {
        d->vendor = "Apple";
        if (d->vendor_cat == VendorCategory::Unknown) {
            d->vendor_cat = VendorCategory::PersonalPhonePC;
        }
    } else if (parsed.kind == BleKind::TileTracker) {
        d->vendor = "Tile";
    } else if (parsed.kind == BleKind::SamsungSmartTag) {
        d->vendor = "Samsung Tag";
    } else if (parsed.kind == BleKind::GoogleFindMy) {
        d->vendor = "Google FMD";
    }

    update_rssi(*d, rssi, now_ms);
    recompute_score(*d, now_ms);
}

void RadarEngine::ingest_ap_scan(const uint8_t bssid[6], const char* ssid,
                                 Band band, uint8_t channel, int8_t rssi, uint32_t now_ms) {
    if (!bssid || is_zero_mac(bssid) || is_multicast(bssid)) return;
    DeviceEntry* d = find_or_alloc(bssid, band, now_ms);
    if (!d) return;

    d->is_ap = true;
    if (channel != 0) d->channel = channel;

    if (ssid && ssid[0] != '\0') {
        sanitize_ascii(reinterpret_cast<const uint8_t*>(ssid),
                       std::strlen(ssid), d->ssid, sizeof(d->ssid));
        d->hidden_ssid = false;
        if (is_camera_ssid(d->ssid)) d->camera_ssid = true;
    } else if (d->ssid[0] == '\0') {
        d->hidden_ssid = true;
    }

    const bool new_in_cycle = (d->pkt_count == 0 || d->last_cycle_seen != cycle_);
    update_rssi(*d, rssi, now_ms);
    if (new_in_cycle) {
        if (band == Band::Wifi5G) wifi_5g_frames_++;
        else wifi_24g_frames_++;
    }
    recompute_score(*d, now_ms);
}

void RadarEngine::roll_window(DeviceEntry& d, uint32_t now_ms, uint32_t window_ms) {
    const uint32_t elapsed = now_ms - d.window_start_ms;
    if (elapsed < window_ms || elapsed == 0) return;

    const float secs = static_cast<float>(elapsed) / 1000.0f;
    const uint32_t new_up = static_cast<uint32_t>(static_cast<float>(d.uplink_window_bytes) / secs);
    const uint32_t new_dn = static_cast<uint32_t>(static_cast<float>(d.downlink_window_bytes) / secs);

    // Smooth baseline slowly while letting active bursts drive spike_ratio immediately.
    const float prev_base = d.baseline_uplink_bps;
    const float floor_bps = 4000.0f;
    const float denom = std::max(prev_base, floor_bps);
    d.spike_ratio = static_cast<float>(new_up) / denom;
    if (d.spike_ratio < 1.0f && new_up == 0) d.spike_ratio = 0.0f;

    if (prev_base <= 0.0f) {
        d.baseline_uplink_bps = static_cast<float>(new_up);
    } else if (new_up < prev_base * 2.2f) {
        // Do not immediately drag the baseline up during a short hand-wave spike.
        d.baseline_uplink_bps = prev_base * 0.85f + static_cast<float>(new_up) * 0.15f;
    } else {
        d.baseline_uplink_bps = prev_base * 0.96f + static_cast<float>(new_up) * 0.04f;
    }

    d.uplink_bps = new_up;
    d.downlink_bps = new_dn;
    d.uplink_window_bytes = 0;
    d.downlink_window_bytes = 0;
    d.window_start_ms = now_ms;
    recompute_score(d, now_ms);
}

void RadarEngine::tick(uint32_t now_ms, uint32_t window_ms) {
    for (auto& d : devices_) {
        if (!d.used) continue;
        roll_window(d, now_ms, window_ms);
    }
}

void RadarEngine::tick_device(uint32_t short_id, uint32_t now_ms, uint32_t window_ms) {
    for (auto& d : devices_) {
        if (d.used && d.short_id == short_id) {
            roll_window(d, now_ms, window_ms);
            break;
        }
    }
}

void RadarEngine::recompute_score(DeviceEntry& d, uint32_t now_ms) {
    d.reasons = 0;
    if (d.trusted) {
        d.risk_score = 0;
        d.risk_tier = RiskTier::Background;
        return;
    }

    int score = 0;
    if (d.band == Band::Ble) {
        switch (d.ble_kind) {
            case BleKind::AppleContinuitySafe:
                score = 5;
                break;
            case BleKind::AppleFindMySeparated: {
                // Colleagues' closed AirPods cases / iPads across a room emit 0x12 0x19.
                // Require close proximity + multi-cycle persistence, and cap at Review
                // so a normal office doesn't scream red Alert.
                if (d.ema_rssi < -56.0f) {
                    score = 22;
                } else {
                    const uint32_t age = now_ms - d.first_seen_ms;
                    if (d.seen_cycles >= 4 && age >= 90000u) {
                        d.reasons |= (kReasonBleTracker | kReasonPersistent | kReasonNearField);
                        score = 48;
                    } else {
                        score = 24;
                    }
                }
                break;
            }
            case BleKind::TileTracker:
            case BleKind::SamsungSmartTag:
            case BleKind::GoogleFindMy: {
                if (d.ema_rssi < -56.0f) {
                    score = 22;
                } else {
                    d.reasons |= (kReasonBleTracker | kReasonNearField);
                    const uint32_t age = now_ms - d.first_seen_ms;
                    if (d.seen_cycles >= 4 && age >= 90000u && d.ema_rssi >= -52.0f) {
                        d.reasons |= kReasonPersistent;
                        score = 74;
                    } else {
                        score = 46;
                    }
                }
                break;
            }
            case BleKind::AppleFindMyNearby:
                score = 12;
                break;
            default:
                score = 5;
                break;
        }
    } else {
        // Wi-Fi 2.4 GHz or 5 GHz multi-signal scoring
        if (d.vendor_cat == VendorCategory::CameraMaker) {
            score += 28;
            d.reasons |= kReasonCameraOui;
        } else if (d.vendor_cat == VendorCategory::IoTModule) {
            score += 18;
            d.reasons |= kReasonIoTOui;
        }

        if (d.camera_ssid) {
            score += 30;
            d.reasons |= kReasonCameraSsid;
        } else if (d.hidden_ssid) {
            // Idle enterprise/mesh hidden BSSIDs stay Background unless paired with
            // camera/IoT traits or sustained uplink traffic.
            score += 18;
            d.reasons |= kReasonHiddenSsid;
        }

        if (d.uplink_bps >= 32000u) {
            score += 36;
            d.reasons |= kReasonUplinkStream;
        } else if (d.uplink_bps >= 12000u) {
            score += 22;
            d.reasons |= kReasonUplinkMedium;
        }

        if (d.spike_ratio >= 2.8f && d.uplink_bps >= 12000u) {
            score += 16;
            d.reasons |= kReasonMotionSpike;
        }

        const bool has_suspicious_trait =
            d.camera_ssid ||
            (d.vendor_cat == VendorCategory::CameraMaker) ||
            (d.uplink_bps >= 10000u) ||
            (d.vendor_cat == VendorCategory::IoTModule && (d.hidden_ssid || d.uplink_bps >= 4000u));
        if (d.ema_rssi >= -55.0f && has_suspicious_trait) {
            score += 15;
            d.reasons |= kReasonNearField;
        }
    }

    // Distance gating: distant wall-attenuated neighbors stay background noise.
    if (d.ema_rssi < -72.0f && score > 28) {
        score = 28;
    }

    if (score > 100) score = 100;
    if (score < 0) score = 0;

    d.risk_score = static_cast<uint8_t>(score);
    if (d.risk_score >= 65) {
        d.risk_tier = RiskTier::Alert;
    } else if (d.risk_score >= 35) {
        d.risk_tier = RiskTier::Review;
    } else {
        d.risk_tier = RiskTier::Background;
    }
}

size_t RadarEngine::trust_nearby(uint32_t now_ms, int8_t min_rssi) {
    size_t count = 0;
    for (auto& d : devices_) {
        if (!d.used) continue;
        if (now_ms - d.last_seen_ms <= 30000u && d.ema_rssi >= static_cast<float>(min_rssi)) {
            if (!d.trusted) {
                d.trusted = true;
                count++;
                recompute_score(d, now_ms);
            }
        }
    }
    return count;
}

void RadarEngine::clear_trust() {
    for (auto& d : devices_) {
        if (d.used && d.trusted) {
            d.trusted = false;
            recompute_score(d, d.last_seen_ms);
        }
    }
}

bool RadarEngine::lock_by_id(uint32_t short_id) {
    for (const auto& d : devices_) {
        if (d.used && d.short_id == short_id) {
            lock_.active = true;
            lock_.short_id = d.short_id;
            lock_.band = d.band;
            lock_.channel = d.channel;
            copy_mac(lock_.mac, d.mac);
            return true;
        }
    }
    return false;
}

bool RadarEngine::lock_strongest_suspect(uint32_t now_ms) {
    const DeviceEntry* best = nullptr;
    for (const auto& d : devices_) {
        if (!d.used || d.trusted) continue;
        if (now_ms - d.last_seen_ms > 60000u) continue;
        if (!best || d.risk_score > best->risk_score ||
            (d.risk_score == best->risk_score && d.ema_rssi > best->ema_rssi)) {
            best = &d;
        }
    }
    if (!best) return false;
    return lock_by_id(best->short_id);
}

void RadarEngine::unlock() {
    lock_ = LockTarget{};
}

const DeviceEntry* RadarEngine::find_by_id(uint32_t short_id) const {
    for (const auto& d : devices_) {
        if (d.used && d.short_id == short_id) return &d;
    }
    return nullptr;
}

const DeviceEntry* RadarEngine::locked_entry() const {
    if (!lock_.active) return nullptr;
    return find_by_id(lock_.short_id);
}

LedMode RadarEngine::recommended_led_mode() const {
    if (lock_.active) return LedMode::FinderLock;
    bool has_review = false;
    bool has_alert = false;
    bool has_any = false;
    for (const auto& d : devices_) {
        if (!d.used || d.trusted) continue;
        has_any = true;
        if (d.risk_tier == RiskTier::Alert) has_alert = true;
        else if (d.risk_tier == RiskTier::Review) has_review = true;
    }
    if (has_alert) return LedMode::AlertRed;
    if (has_review) return LedMode::ReviewAmber;
    return has_any ? LedMode::ClearGreen : LedMode::ScanCyan;
}

EngineStats RadarEngine::stats(uint32_t now_ms, uint32_t active_ttl_ms) const {
    EngineStats s;
    s.total_wifi_24g_frames = wifi_24g_frames_;
    s.total_wifi_5g_frames = wifi_5g_frames_;
    s.total_ble_advs = ble_advs_;
    s.cycle = cycle_;
    for (const auto& d : devices_) {
        if (!d.used) continue;
        if (d.trusted) s.trusted_count++;
        if (now_ms - d.last_seen_ms > active_ttl_ms) continue;
        s.active_devices++;
        if (d.band == Band::Wifi24G) s.active_24g++;
        else if (d.band == Band::Wifi5G) s.active_5g++;
        else s.active_ble++;
        if (!d.trusted) {
            if (d.risk_tier == RiskTier::Alert) s.alert_count++;
            else if (d.risk_tier == RiskTier::Review) s.review_count++;
        }
    }
    return s;
}

size_t RadarEngine::get_top_devices(const DeviceEntry** out, size_t max_out,
                                    uint32_t now_ms, uint32_t active_ttl_ms) const {
    if (!out || max_out == 0) return 0;
    const DeviceEntry* all[kMaxDevices];
    size_t total = 0;
    for (const auto& d : devices_) {
        if (!d.used) continue;
        if (now_ms - d.last_seen_ms > active_ttl_ms) continue;
        all[total++] = &d;
    }
    // Sort ALL active devices before truncating so high-risk targets never hide past max_out.
    std::sort(all, all + total, [](const DeviceEntry* a, const DeviceEntry* b) {
        if (a->trusted != b->trusted) return !a->trusted;
        if (a->risk_score != b->risk_score) return a->risk_score > b->risk_score;
        if (a->uplink_bps != b->uplink_bps) return a->uplink_bps > b->uplink_bps;
        return a->ema_rssi > b->ema_rssi;
    });
    const size_t n = std::min(total, max_out);
    for (size_t i = 0; i < n; ++i) {
        out[i] = all[i];
    }
    return n;
}

}  // namespace rg
