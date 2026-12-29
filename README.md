# RoomGuard

[![CI](https://github.com/billionsheep/roomguard/actions/workflows/ci.yml/badge.svg)](https://github.com/billionsheep/roomguard/actions/workflows/ci.yml)
[![Live Web Flasher & Dashboard](https://img.shields.io/badge/Try_Online-10s_Flasher_%26_Demo-0EA5E9?logo=googlechrome&logoColor=white)](https://billionsheep.github.io/roomguard/)
[![ESP32-C5](https://img.shields.io/badge/ESP32--C5-2.4G_%2B_5G_%2B_BLE_5-1FD08E)](https://billionsheep.github.io/roomguard/)
[![License: MIT](https://img.shields.io/badge/License-MIT-F5A524)](LICENSE)

[简体中文](README.zh-CN.md) · [Live Web Flasher & Dashboard](https://billionsheep.github.io/roomguard/) · [PRD](docs/PRD.md) · [Architecture](docs/ARCHITECTURE.md) · [Roadmap](docs/ROADMAP.md) · [Contributing](CONTRIBUTING.md)

**A pocket dual-band (`2.4 GHz + 5 GHz + BLE 5`) travel & hotel privacy radar on `ESP32-C5` — flash in 10 seconds straight from your browser, and get a plain-language room safety verdict instead of raw packet dumps.**

![RoomGuard Room Security Verdict Dashboard](docs/assets/dashboard-preview.png)

## Try Online in 10 Seconds

Open **[https://billionsheep.github.io/roomguard/](https://billionsheep.github.io/roomguard/)** in Chrome or Edge — or browse the **[ESP 10s ToyBox Hub (`/hub/`)](https://billionsheep.github.io/roomguard/hub/)** to auto-detect your board and flash **RoomGuard**, **[martin-ger/esp32_nat_router](https://github.com/martin-ger/esp32_nat_router)** (pocket travel Wi-Fi router, 5 GHz on C5), or **[wled/WLED](https://github.com/wled/WLED)** (smart ambient LEDs, EUPL-1.2) right in your browser:

- **No hardware yet?** Click **Demo Mode** to switch across *Safe Room*, *2 To Review*, and *High Alert (Camera + AirTag)* and test the Geiger proximity meter + 10-second wave-hand verifier.
- **Have an `ESP32-C5` board?** Click **10s Flash Firmware** (powered by [`esptool-js@0.8.0`](https://github.com/espressif/esptool-js) — zero IDE, zero terminal, zero drivers). After flashing **`v0.3.0`**, pick whichever connection works best for your device:
  - **Bluetooth Live (`WebBluetooth` · Android Chrome / Desktop)**: stay on 5G / Wi-Fi internet! Tap **Bluetooth Live** and select `RoomGuard`.
  - **Android `Type-C` One-Cable (`WebUSB`)**: plug the board straight into your Android phone (no power bank needed!) and tap **USB / Android Cable** — if the phone OS locks USB CDC, keep the cable for power and tap **Bluetooth Live**.
  - **iPhone / Zero-App Wi-Fi Fallback**: plug into any power bank, join Wi-Fi **`RoomGuard-192.168.4.1`**, and open **`http://rg.local`** (mDNS — never hijacked by cellular data!) or **`http://192.168.4.1`**. (Or use the free Bluefy browser for iOS WebBluetooth.)

## Why RoomGuard?

| Feature | **RoomGuard (`ESP32-C5`)** | Legacy 2.4G ESP32 Scanners | Cheap RF LED Wands |
| :--- | :---: | :---: | :---: |
| **5 GHz hidden Wi-Fi cameras** | **Yes (dual-band hopping)** | Blind (2.4 GHz only) | Unreliable / false alerts |
| **BLE tracker detection (AirTag / Tile / SmartTag / Google FMD)** | **Yes (passive + persistence)** | Rare / basic | No |
| **Plain-language room verdict (`Safe / Review / Alert`)** | **Yes (240° gauge)** | Raw MAC/SSID dump | Red light blinks at everything |
| **10-second wave-hand motion-spike check** | **Yes (camera vs. appliance)** | No | No |
| **10-second browser flasher (zero IDE)** | **Yes (`WebSerial`)** | CLI / Arduino IDE | N/A |
| **100% passive & legal (no deauth / no jamming)** | **Yes** | Often includes offensive tools | Yes |

## Bench-Verified Hardware Metrics

Tested on real **Waveshare `ESP32-C5-WIFI6-KIT` (`N32R8`, `ESP32-C5 rev v1.2`, 32 MB Flash / 8 MB PSRAM)** in a busy office environment (`96` active radios) using the single merged release image (`roomguard-esp32c5-v0.3.0.bin`, `1,468,528` bytes @ `0x2000`, flashed in `7.2s` @ `1635 kbit/s`):

- **3-path connectivity live together**: `ble_gatt: true` (`WebBluetooth`), `WebUSB` / `WebSerial`, and SoftAP **`RoomGuard-192.168.4.1`** + multicast mDNS (`rg.local` / `roomguard.local` / `sao.local`) + `Host` redirect + RFC 8910 DHCP Option 114.
- **Zero office false positives**: `96` active devices (`a24: 26`, **`a5: 32`**, `able: 38`) → **`review: 0`, `alert: 0`**, `f24: 275`, `f5: 313`, `ble: 549`, `scan_err: 0`, `dropped: 0`, `errors: 0`.
- **Instant lock/unlock**: Hardware-verified `LOCK → UNLOCK` cycle plus optimistic 0ms UI unlock with 3× retry.

## How Noise & False Positives Are Eliminated

1. **Distance gating**: Weak neighbor/hallway signals (`RSSI < -72 dBm`) drop into the collapsed background bucket.
2. **Multi-signal Wi-Fi risk scoring (0–100)**: Combines camera/IoT OUI prefixes, hidden SSIDs / camera hotspot keywords, sustained `ToDS` uplink stream throughput, and near-field proximity — a router OUI alone never triggers an alert.
3. **10-second wave-hand motion-spike verifier**: In Geiger Finder mode, hold still 3s (baseline), then wave in front of the suspect object for 7s. Encrypted camera video streams spike uplink bitrate sharply; routers and idle bulbs stay flat.
4. **BLE tracker persistence & Apple Continuity safety**: Distinguishes everyday nearby Apple devices (`0x10`/`0x07`/`0x09`) from separated Find My / AirTag (`0x12`), Tile (`0xFEED`), Samsung SmartTag (`0xFD5A`), and Google Find My Device (`0xFE2C`), requiring multi-cycle persistence to ignore passing pedestrians.
5. **1-tap RAM-only allowlist (`TRUST`)**: Exclude your own phone/laptop in one click — stored strictly in RAM, cleared on power-off.

## Supported Boards & Pinout

| Target (`env`) | Board | Wi-Fi | BLE | LED / RGB | Button | Status |
| :--- | :--- | :---: | :---: | :---: | :---: | :--- |
| **`waveshare_esp32c5`** | Waveshare `ESP32-C5-WIFI6-KIT` (`N32R8`) | **2.4 + 5 GHz** | BLE 5 | `GPIO27` (WS2812B) | `GPIO28` (`BOOT`) | **Bench-verified flagship** |
| `xiao_esp32c5` | Seeed XIAO ESP32-C5 | **2.4 + 5 GHz** | BLE 5 | `GPIO27` | `GPIO28` (`BOOT`) | Build target configured |
| `xiao_esp32s3` | Seeed XIAO ESP32-S3 | 2.4 GHz | BLE 5 | `GPIO21` | `GPIO0` (`BOOT`) | 2.4G fallback target |

### Standalone Board Controls (`GPIO27` / `GPIO28`)

- **Cyan breathing**: Passive dual-band + BLE sweep running
- **Green solid**: Room clear (no near-field high-risk camera or persistent tracker)
- **Amber pulse**: Nearby signal worth reviewing
- **Red fast blink**: High-risk stream or persistent separated tracker
- **Short-press `BOOT` (`GPIO28`)**: Lock/unlock strongest suspect for handheld Geiger strobe homing
- **Long-press `BOOT` (`GPIO28`, ≥1.2s)**: Add very-close own devices to RAM allowlist (`TRUST`)

## Run Unit Tests & Build From Source

### Host Unit Tests (`< 1s`, zero hardware required)

`lib/rg_core/` is pure C++17 with zero ESP-IDF/Arduino headers and synthetic RFC vectors (`02:00:00:...`):

```bash
clang++ -std=c++17 -Wall -Wextra -Werror \
  -Ilib/rg_core lib/rg_core/rg_core.cpp tests/test_rg_core.cpp \
  -o /tmp/test_rg_core && /tmp/test_rg_core
```

### Firmware Build (ESP-IDF `5.5.5` / PlatformIO)

```bash
pio run -e waveshare_esp32c5
```

Prebuilt merged firmware (`roomguard-esp32c5-v0.3.0.bin`, flash offset **`0x2000`**) + `SHA256SUMS.txt` are published under **[Releases](https://github.com/billionsheep/roomguard/releases/tag/v0.3.0)**.

## Roadmap

- [x] **M0** · Pure C++17 detection engine (`lib/rg_core`) & host unit tests
- [x] **M1** · Live dual-band `ESP32-C5` passive radar firmware (`2.4G → 5G → BLE`)
- [x] **M2** · Plain-language 240° Room Security Verdict Dashboard + 10s wave-hand verifier (USB WebSerial **+ standalone `RoomGuard-XXXX` phone SoftAP portal**)
- [x] **M3** · 10-second browser WebSerial firmware flasher (`esptool-js@0.8.0`) + GitHub Pages & Release pipeline
- [ ] **M4** · Controlled real-room accuracy & false-positive calibration (30-min soak test)
- [ ] **M5** · Handheld hotel-room demo & community BOM / 3D case contributions

See [docs/ROADMAP.md](docs/ROADMAP.md) for detailed gates and measured evidence.

## Privacy, Legal Safety & Honest Limitations

- **100% passive listen-only**: Zero deauth, zero jamming, zero packet injection, zero rogue APs, zero credential capture.
- **No PII stored or leaked**: Middle MAC octets are masked on-device (`AA:BB:CC:**:**:DD`) and in browser flash logs; nothing is written to flash.
- **Honest scope**: A radio scanner **cannot** detect purely offline (SD-card-only) cameras that never emit Wi-Fi or Bluetooth signals. Always pair RF scanning with the built-in **60-second offline lens physical checklist** (IR dot check, flashlight lens glint, mirror finger test).

## Contributing

Contributions take 5 minutes — add a camera/IoT OUI prefix, a hotspot keyword, a board pinout mapping, or UI translations! See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

MIT — see [LICENSE](LICENSE). The vendored browser flasher bundle (`web/vendor/esptool-bundle.js`) is [`esptool-js`](https://github.com/espressif/esptool-js) (Apache-2.0, see `web/vendor/LICENSE.esptool-js`).
