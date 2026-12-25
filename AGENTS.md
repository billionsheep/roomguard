# RoomGuard — Agent Engineering Rules

You are building **RoomGuard**: a consumer-friendly, **100% passive, legal** dual-band (**2.4 GHz + 5 GHz Wi-Fi + BLE**) travel & hotel privacy radar for **ESP32-C5**, **ESP32-S3**, and **Seeed XIAO ESP32** boards, paired with a **10-second browser WebSerial flasher** (`ESP Web Tools`) and an **in-browser mobile radar UI** (zero app install).

## 1. Hard Legal & Safety Boundaries (Non-Negotiable)

- **PASSIVE LISTENING ONLY**: RoomGuard MUST NEVER perform deauthentication, disassociation, jamming, packet injection, active probing of private devices, rogue AP spoofing, or credential capture.
- **NO REAL PII IN GIT**: Never commit real MAC addresses, real SSIDs, hotel names, or raw `.pcap` captures from the user's environment. All unit tests must use synthetic RFC-compliant test vectors (e.g., locally administered MACs `02:00:00:...`).
- **HONEST SCOPE**: Always communicate clearly that RF scanning detects *wireless* cameras and BLE trackers via heuristics + proximity — it cannot detect purely offline SD-card-only cameras.

## 2. Known ESP32-C5 Hardware Constraints (Do Not Forget)

1. **Single active Wi-Fi band at a time**: ESP32-C5 supports 2.4 GHz **or** 5 GHz, not both simultaneously. Use **time-division band hopping** (`2.4 GHz sweep -> 5 GHz sweep -> BLE sweep`), explicitly shutting down or yielding the opposing radio mode to prevent early IDF `BLE + 5 GHz` coexistence crashes.
2. **Raw 802.11 Frame Control parsing**: Never rely solely on `wifi_promiscuous_pkt_type_t` on ESP32-C5 (early IDF builds misclassify some frames). Inspect raw FC bits directly: `uint8_t ftype = (payload[0] >> 2) & 0x03; uint8_t fsub = (payload[0] >> 4) & 0x0F;`.
3. **Platform targets to keep compiling cleanly**:
   - `waveshare_esp32c5` (flagship bench target: **Waveshare `ESP32-C5-WIFI6-KIT` `N32R8`**, rev v1.2, 32 MB Flash, 8 MB PSRAM, `GPIO27` WS2812B RGB LED [strapping pin — init post-boot via `led_strip`/RMT], `GPIO28` active-low BOOT button, USB D−/D+ `GPIO13`/`GPIO14`, internal Flash/PSRAM `GPIO15`–`GPIO22`)
   - `xiao_esp32c5` (compact dual-band pocket build: 2.4 + 5 GHz Wi-Fi + BLE 5)
   - `esp32s3` / `xiao_esp32s3` / `xiao_esp32c3` (2.4 GHz Wi-Fi + BLE 5 fallback builds; optional buzzer/LED pin mapping)

## 3. Core Engineering Discipline

- **Follow the PRD as UX truth**: Read [docs/PRD.md](docs/PRD.md) before designing detection thresholds, RGB/button UX (`GPIO27`/`GPIO28`), mobile radar cards, or WebSerial flows.
- **Test pure detection logic on host first**: Put OUI lookup, 802.11 frame parsing, camera-stream burst scoring, BLE Find My / SmartTag / Tile / Google FMD advertisement parsing, persistence scoring, and RSSI smoothing inside pure C/C++ (`lib/rg_core/`) with zero Arduino/IDF dependencies so `gcc`/`clang` host unit tests run in `< 1s` without hardware attached.
- **One milestone at a time**: Follow `docs/ROADMAP.md` (`M0 -> M5`), run the milestone's verification gate, record measured numbers in `Evidence`, and make a clean atomic Git commit before moving on.
- **No premature promo bloat**: No fake demos or marketing packs until real hardware flashing & live radar sweep work end-to-end.
