#include "rg_core.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace rg;

static std::vector<uint8_t> make_beacon(const uint8_t bssid[6], const char* ssid) {
    std::vector<uint8_t> pkt(36, 0);
    pkt[0] = 0x80;  // Type=Mgmt (0), Subtype=Beacon (8)
    pkt[1] = 0x00;
    std::memcpy(&pkt[10], bssid, 6);  // addr2
    std::memcpy(&pkt[16], bssid, 6);  // addr3
    const size_t slen = ssid ? std::strlen(ssid) : 0;
    pkt.push_back(0x00);
    pkt.push_back(static_cast<uint8_t>(slen));
    for (size_t i = 0; i < slen; ++i) pkt.push_back(static_cast<uint8_t>(ssid[i]));
    return pkt;
}

static std::vector<uint8_t> make_data(const uint8_t addr1[6], const uint8_t addr2[6],
                                      bool to_ds, bool from_ds) {
    std::vector<uint8_t> pkt(24, 0);
    pkt[0] = 0x08;  // Type=Data (2), Subtype=Data (0)
    pkt[1] = static_cast<uint8_t>((to_ds ? 0x01 : 0x00) | (from_ds ? 0x02 : 0x00));
    std::memcpy(&pkt[4], addr1, 6);
    std::memcpy(&pkt[10], addr2, 6);
    return pkt;
}

int main() {
    const uint8_t ap_mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
    // Synthetic MAC with Hikvision prefix is NOT used to avoid real OUIs where possible;
    // test hidden 5G camera via locally-administered MAC + hidden SSID + uplink stream.
    const uint8_t cam5g_mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x10};
    const uint8_t cam_oui_mac[6] = {0x24, 0x0F, 0x9B, 0x00, 0x00, 0x11};
    const uint8_t neighbor_sta[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x22};
    const uint8_t my_phone_mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    const uint8_t airtag_mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0xAA};
    const uint8_t iphone_ble[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0xBB};

    // 1. Raw Frame Control parsing + hidden 5GHz camera with ToDS uplink burst
    RadarEngine engine;
    engine.begin_cycle();
    auto hidden_beacon = make_beacon(cam_oui_mac, "");
    engine.ingest_wifi(hidden_beacon.data(), hidden_beacon.size(), hidden_beacon.size(),
                       Band::Wifi5G, 36, -50, 1000);
    auto up_frame = make_data(ap_mac, cam_oui_mac, true, false);
    for (int i = 0; i < 40; ++i) {
        engine.ingest_wifi(up_frame.data(), up_frame.size(), 1400,
                           Band::Wifi5G, 36, -49, 1050 + i * 20);
    }
    engine.tick(2000, 1000);
    const auto* cam = engine.find_by_id(hash_mac_id(cam_oui_mac, Band::Wifi5G));
    assert(cam != nullptr);
    assert(cam->hidden_ssid);
    assert(cam->uplink_bps >= 35000u);
    assert(cam->risk_score >= 75);
    assert(cam->risk_tier == RiskTier::Alert);
    assert((cam->reasons & kReasonHiddenSsid) != 0);
    assert((cam->reasons & kReasonUplinkStream) != 0);
    assert((cam->reasons & kReasonCameraOui) != 0);

    // 2. Neighbor FromDS downlink at -78 dBm stays Background
    auto dn_frame = make_data(neighbor_sta, ap_mac, false, true);
    for (int i = 0; i < 60; ++i) {
        engine.ingest_wifi(dn_frame.data(), dn_frame.size(), 1400,
                           Band::Wifi24G, 6, -78, 1050 + i * 15);
    }
    engine.tick(2100, 1000);
    const auto* nb = engine.find_by_id(hash_mac_id(neighbor_sta, Band::Wifi24G));
    assert(nb != nullptr);
    assert(nb->risk_score < 30);
    assert(nb->risk_tier == RiskTier::Background);
    assert(nb->uplink_bps == 0);

    // 3. Hand-wave 4x uplink motion spike raises spike_ratio >= 3.0
    auto cam2_up = make_data(ap_mac, cam5g_mac, true, false);
    // Baseline: ~8 KB/s for several windows
    for (uint32_t w = 0; w < 4; ++w) {
        const uint32_t base_t = 10000 + w * 1000;
        for (int i = 0; i < 8; ++i) {
            engine.ingest_wifi(cam2_up.data(), cam2_up.size(), 1000,
                               Band::Wifi5G, 149, -52, base_t + i * 50);
        }
        engine.tick_device(hash_mac_id(cam5g_mac, Band::Wifi5G), base_t + 1000, 1000);
    }
    // Hand-wave burst right in the next 1-second window [14000..15000]: ~40 KB/s (5x baseline)
    for (int i = 0; i < 40; ++i) {
        engine.ingest_wifi(cam2_up.data(), cam2_up.size(), 1000,
                           Band::Wifi5G, 149, -52, 14050 + i * 20);
    }
    engine.tick_device(hash_mac_id(cam5g_mac, Band::Wifi5G), 15000, 1000);
    const auto* cam2 = engine.find_by_id(hash_mac_id(cam5g_mac, Band::Wifi5G));
    assert(cam2 != nullptr);
    assert(cam2->spike_ratio >= 3.0f);
    assert((cam2->reasons & kReasonMotionSpike) != 0);

    // 4. BLE: safe Apple Continuity Nearby (0x10) vs separated Find My (0x12 0x19) vs Tile
    const uint8_t iphone_adv[] = {0x07, 0xFF, 0x4C, 0x00, 0x10, 0x04, 0x11, 0x22};
    const uint8_t airtag_adv[] = {
        0x1E, 0xFF, 0x4C, 0x00, 0x12, 0x19, 0x04,
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24
    };
    const uint8_t distant_airtag_mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0xAC};
    engine.ingest_ble(iphone_ble, iphone_adv, sizeof(iphone_adv), -50, 20000);
    engine.ingest_ble(distant_airtag_mac, airtag_adv, sizeof(airtag_adv), -69, 20000);
    engine.ingest_ble(airtag_mac, airtag_adv, sizeof(airtag_adv), -50, 20000);
    const auto* safe_phone = engine.find_by_id(hash_mac_id(iphone_ble, Band::Ble));
    const auto* dtag = engine.find_by_id(hash_mac_id(distant_airtag_mac, Band::Ble));
    const auto* tag = engine.find_by_id(hash_mac_id(airtag_mac, Band::Ble));
    assert(safe_phone != nullptr && safe_phone->ble_kind == BleKind::AppleContinuitySafe);
    assert(safe_phone->risk_tier == RiskTier::Background);
    assert(dtag != nullptr && dtag->ble_kind == BleKind::AppleFindMySeparated);
    assert(dtag->risk_tier == RiskTier::Background);
    assert(tag != nullptr && tag->ble_kind == BleKind::AppleFindMySeparated);
    assert(tag->risk_tier == RiskTier::Background);

    // Close separated Find My escalates to Review (never office Alert spam) after >=4 cycles & >=90s;
    // distant desk Find My (-69 dBm) stays Background.
    engine.begin_cycle();
    engine.ingest_ble(distant_airtag_mac, airtag_adv, sizeof(airtag_adv), -69, 55000);
    engine.ingest_ble(airtag_mac, airtag_adv, sizeof(airtag_adv), -50, 55000);
    engine.begin_cycle();
    engine.ingest_ble(distant_airtag_mac, airtag_adv, sizeof(airtag_adv), -69, 85000);
    engine.ingest_ble(airtag_mac, airtag_adv, sizeof(airtag_adv), -50, 85000);
    engine.begin_cycle();
    engine.ingest_ble(distant_airtag_mac, airtag_adv, sizeof(airtag_adv), -69, 115000);
    engine.ingest_ble(airtag_mac, airtag_adv, sizeof(airtag_adv), -50, 115000);
    assert(dtag->risk_tier == RiskTier::Background);
    assert(tag->risk_tier == RiskTier::Review);
    assert((tag->reasons & kReasonPersistent) != 0);

    // Dedicated third-party tag (Tile) close (-48 dBm) & persistent escalates to Alert
    const uint8_t tile_mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0xAD};
    const uint8_t tile_adv_live[] = {0x03, 0x03, 0xED, 0xFE};
    RadarEngine tag_eng;
    tag_eng.begin_cycle();
    tag_eng.ingest_ble(tile_mac, tile_adv_live, sizeof(tile_adv_live), -48, 1000);
    tag_eng.begin_cycle();
    tag_eng.ingest_ble(tile_mac, tile_adv_live, sizeof(tile_adv_live), -48, 35000);
    tag_eng.begin_cycle();
    tag_eng.ingest_ble(tile_mac, tile_adv_live, sizeof(tile_adv_live), -48, 70000);
    tag_eng.begin_cycle();
    tag_eng.ingest_ble(tile_mac, tile_adv_live, sizeof(tile_adv_live), -48, 100000);
    const auto* tile_e = tag_eng.find_by_id(hash_mac_id(tile_mac, Band::Ble));
    assert(tile_e != nullptr && tile_e->risk_tier == RiskTier::Alert);
    assert((tile_e->reasons & kReasonPersistent) != 0);

    // 5. Tile / SmartTag / Google FMD UUID parsing
    const uint8_t tile_adv[] = {0x03, 0x03, 0xED, 0xFE};
    const uint8_t samsung_adv[] = {0x03, 0x03, 0x5A, 0xFD};
    const uint8_t google_adv[] = {0x04, 0x16, 0xAA, 0xFE, 0x41};
    assert(parse_ble_adv(tile_adv, sizeof(tile_adv)).kind == BleKind::TileTracker);
    assert(parse_ble_adv(samsung_adv, sizeof(samsung_adv)).kind == BleKind::SamsungSmartTag);
    assert(parse_ble_adv(google_adv, sizeof(google_adv)).kind == BleKind::GoogleFindMy);

    // 6. trust_nearby zeroes out personal phone at -38 dBm
    auto my_beacon = make_beacon(my_phone_mac, "IPC-Test");
    engine.ingest_wifi(my_beacon.data(), my_beacon.size(), my_beacon.size(),
                       Band::Wifi24G, 1, -38, 120000);
    const auto* mine = engine.find_by_id(hash_mac_id(my_phone_mac, Band::Wifi24G));
    assert(mine != nullptr && mine->risk_score > 0);
    const size_t trusted_now = engine.trust_nearby(120500, -48);
    assert(trusted_now >= 1);
    assert(mine->trusted && mine->risk_score == 0);

    // 7. Proximity mapping & lock target
    assert(rssi_to_proximity(-90.0f) == 0);
    assert(rssi_to_proximity(-25.0f) == 100);
    assert(rssi_to_proximity(-57.5f) == 50);
    assert(engine.lock_by_id(tag->short_id));
    assert(engine.recommended_led_mode() == LedMode::FinderLock);
    engine.unlock();
    assert(!engine.lock_target().active);

    // 8. Camera SSID keyword detection
    assert(is_camera_ssid("V380_12345"));
    assert(is_camera_ssid("IPC-9876"));
    assert(is_camera_ssid("MV12345678"));
    assert(!is_camera_ssid("Hotel_Guest_5G"));
    assert(!is_camera_ssid("MVNO_Mobile"));

    // 9. Office negative test: idle 5 GHz hidden enterprise AP at -33 dBm stays Background;
    // hidden CameraMaker AP at -48 dBm hits Review.
    const uint8_t ap_5g_bssid[6] = {0x02, 0x00, 0x00, 0x11, 0x22, 0x33};
    engine.begin_cycle();
    engine.ingest_ap_scan(ap_5g_bssid, "", Band::Wifi5G, 36, -33, 125000);
    const auto* ap5 = engine.find_by_id(hash_mac_id(ap_5g_bssid, Band::Wifi5G));
    assert(ap5 != nullptr && ap5->is_ap && ap5->hidden_ssid && ap5->channel == 36);
    assert(ap5->risk_tier == RiskTier::Background && ap5->risk_score < 35);
    assert(engine.stats(125000).total_wifi_5g_frames >= 1);

    const uint8_t cam_ap_5g[6] = {0x24, 0x0F, 0x9B, 0x11, 0x22, 0x44};
    engine.ingest_ap_scan(cam_ap_5g, "", Band::Wifi5G, 149, -48, 125000);
    const auto* cap5 = engine.find_by_id(hash_mac_id(cam_ap_5g, Band::Wifi5G));
    assert(cap5 != nullptr && cap5->risk_tier == RiskTier::Review);

    // 10. get_top_devices sorts ALL active devices before truncating to max_out
    RadarEngine sort_eng;
    sort_eng.begin_cycle();
    for (uint8_t i = 1; i <= 30; ++i) {
        uint8_t bm[6] = {0x02, 0x00, 0x00, 0x33, 0x00, i};
        sort_eng.ingest_ap_scan(bm, "OfficeWiFi", Band::Wifi24G, 6, -65, 5000);
    }
    uint8_t alert_mac[6] = {0x24, 0x0F, 0x9B, 0x44, 0x55, 0x66};
    sort_eng.ingest_ap_scan(alert_mac, "IPC-99", Band::Wifi5G, 149, -45, 5000);
    const DeviceEntry* top[18];
    const size_t tn = sort_eng.get_top_devices(top, 18, 5500, 60000);
    assert(tn == 18);
    assert(top[0]->short_id == hash_mac_id(alert_mac, Band::Wifi5G));
    assert(top[0]->risk_tier == RiskTier::Alert);

    std::printf("rg_core host unit tests: ALL PASSED\n");
    return 0;
}
