# RoomGuard Execution Plan (M0 – M5)

> **Verified Bench Hardware (2026-12-25)**: **Waveshare `ESP32-C5-WIFI6-KIT` (`N32R8`)** — `ESP32-C5 (rev v1.2)` · Wi-Fi 6 Dual-Band (2.4 GHz + 5 GHz) · BLE 5 · 240 MHz · 48 MHz XTAL · **32 MB Flash / 8 MB PSRAM** · `GPIO27` WS2812B RGB LED · `GPIO28` BOOT button · USB-Serial/JTAG (`esptool v5.3.0`, `ESP-IDF 5.5.5`, `PlatformIO 6.2.0`). *Product & UX source of truth: [PRD.md](PRD.md). No real board MAC or local SSID/BSSID values are committed.*

## Product Positioning (Why This Can Go Viral)

- **3-second consumer hook**: *A ¥25 / $6 pocket travel & hotel privacy radar that catches both 2.4 GHz & **5 GHz** wireless cameras and follow-me BLE trackers (AirTag / Tile / SmartTag / Google Find My) — flashed straight from Chrome in 10 seconds, viewed right in your phone browser with zero app install.*
- **Unfair technical moat**: Most existing ESP32 scanners (including Marauder clones) are **2.4 GHz only** and blind to modern 5 GHz cameras. `ESP32-C5` unlocks true dual-band scanning in a sub-$10 pocket chip.
- **100% legal, passive-only**: Listen-only. Zero deauth, zero jamming, zero packet injection, zero credential capture.

## Target Matrix

| Env | Board | Wi-Fi | BLE | Notes |
| :--- | :--- | :---: | :---: | :--- |
| `waveshare_esp32c5` | Waveshare `ESP32-C5-WIFI6-KIT` (`N32R8`) | **2.4 + 5 GHz** | BLE 5 | Flagship bench target (`GPIO27` RGB, `GPIO28` BOOT) |
| `xiao_esp32c5` | Seeed XIAO ESP32-C5 | **2.4 + 5 GHz** | BLE 5 | Compact travel build |
| `esp32s3` / `xiao_esp32s3` | ESP32-S3 / XIAO S3 | 2.4 GHz | BLE 5 | Mainstream fallback build |

---

## [x] M0 · Repo Scaffold, `platformio.ini` & Pure Detection Core (`lib/rg_core`)

- **Scope**:
  - Set up PlatformIO ESP-IDF (`5.5.5`) project layout with `waveshare_esp32c5` (`GPIO27` WS2812B / `GPIO28` BOOT), `xiao_esp32c5`, and `xiao_esp32s3` environments (`sdkconfig.defaults` configured for USB-Serial/JTAG console + 48 MHz XTAL + Wi-Fi/BLE coexistence safety).
  - Build pure C++17 `lib/rg_core/` (zero ESP-IDF/Arduino headers), matching the anti-false-positive model in [PRD.md](PRD.md):
    - Raw 802.11 Frame Control parser (`type`/`subtype` from `payload[0]`, safe against C5 IDF packet-type misclassification).
    - Compact OUI vendor lookup table (consumer cameras, IoT chips, common routers, phones).
    - Multi-signal Wi-Fi risk scorer (hidden SSID + camera SoftAP keywords + vendor + sustained uplink burst heuristic + distance gating `< -72 dBm` background).
    - Passive BLE tracker parser separating Apple Continuity daily devices (`0x10`/`0x07`/`0x09`) from separated Find My / AirTag (`0x12`), Tile (`0xFEED`), Samsung SmartTag (`0xFD5A`), and Google Find My Device (`0xFE2C`).
    - Cross-sweep persistence tracker (≥3 cycles, >90s to suppress passing hallway strangers) + RAM-only 1-tap "Trust My Devices" baseline whitelist.
    - EMA RSSI smoother + normalized proximity distance tier (`0–100`) for Geiger Finder mode.
- **Hard Gate**:
  - Host `clang++` unit test suite passes 100% on synthetic RFC vectors (`02:00:00:...`, zero real captures).
  - Clean `waveshare_esp32c5` firmware compilation check.
- **Evidence**:
  - `tests/test_rg_core.cpp` passed under `clang++ -std=c++17 -Wall -Wextra -Werror`.
  - Built `waveshare_esp32c5` (ESP-IDF `5.5.5`, custom `partitions.csv` with `3 MB` factory app) via `ninja` + `esptool v5.3.0` (`bootloader.bin`: 22,128 B @ `0x2000`, `partition-table.bin`: 3,072 B @ `0x8000`, `roomguard.bin`: 1,178,320 B @ `0x10000`). Note: `pio run` hit a local `tool-scons` version mismatch (`FortranCommon`), so CMake/Ninja + `esptool` was used directly.

## [x] M1 · Live Dual-Band Passive Radio Firmware on Real `ESP32-C5`

- **Scope**:
  - Implement time-division radio scheduler (`2.4 GHz ch 1-13 -> 5 GHz ch 36-165 -> BLE 5 passive sweep`) avoiding concurrent `5 GHz + BLE` instability.
  - Emit structured newline-delimited JSON telemetry over USB-Serial/JTAG (`boot`, `cycle`, `lock`, `event`) with privacy-masked MAC prefixes (`AA:BB:CC:**:**:XX`).
  - Support live serial commands: `STATUS`, `TRUST`, `CLEAR`, `PAUSE`, `RESUME`, `LOCK AUTO`, `LOCK <hex>`, `UNLOCK`.
  - Implement Waveshare `GPIO27` WS2812B 5-state LED feedback (cyan breathing / green clear / amber review / red alert / Geiger finder strobe) and `GPIO28` BOOT button (short-press lock/unlock target, long-press `TRUST`).
- **Hard Gate**:
  - Flash directly to connected Waveshare `ESP32-C5-WIFI6-KIT (N32R8, rev v1.2, 32 MB)` via USB-Serial/JTAG.
  - Capture real live JSON confirming **both 2.4 GHz and 5 GHz Wi-Fi frames + BLE advertisements** observed with zero panics / watchdog resets.
- **Evidence**:
  - Flashed & hash-verified all 3 partitions on `/dev/cu.usbmodem1101` (`roomguard.bin` 1,178,320 B / 733,896 compressed in 5.6 s @ 1682.6 kbit/s).
  - Live serial capture (cycles 21–24, uptime `69.2 s → 79.3 s`, **~3.27 s per full dual-band + BLE sweep**): `f24: 62 → 71`, `f5: 312 → 359`, `ble: 605 → 729`, `dropped: 0`, `active: 41` (`a24: 4`, `a5: 23`, `able: 14`), `review: 2`, `alert: 0`, `non_json: 0`, `errors: 0`. `STATUS` command verified live.
  - *Note*: Live 3-minute soak + `GPIO27` RGB color-order eyeball check + `BOOT` button & SoftAP toggle (`MODE <scan|ap>`) carry into M2/M4.

## [x] M2 · Bilingual Mobile Radar UI + Geiger Counter Proximity Mode

- **Scope**:
  - Build a crisp, zero-dependency, single-file HTML/SVG/WebAudio Room Security Verdict Dashboard (`web/index.html`) following the 3-mode UX in [PRD.md](PRD.md):
    - Bilingual **中 / EN** toggle, 240° Safe/Review/Alert verdict gauge, and 1-tap **"Trust My Devices"** RAM baseline filter.
    - Labeled 3-ring room proximity radar separating background signals from `Review` / `Alert` threats.
    - Plain-language suspicious device cards + **Geiger Finder Mode** + interactive **10-second wave-hand motion-spike verifier**.
    - **Offline-Camera Physical Checklist**: honest mirror / lens-glint / IR-dot walkthrough.
  - Dual transport: **USB WebSerial** + **SoftAP Captive Portal** (`RoomGuard-XXXX` @ `http://192.168.4.1`, gzipped into `src/web_index_gz.hpp` via `tools/embed_web.py`).
- **Hard Gate**:
  - Verified on both live USB WebSerial stream from `ESP32-C5` and standalone `APSTA` SoftAP dual-band passive scan (`2.4G + 5G + BLE`) with zero errors.
- **Evidence**:
  - USB WebSerial Verdict Dashboard verified with zero JS/console errors across idle, calibrating, 3-scenario demo, Geiger homing, 10s wave-hand verifier, and ZH/EN toggle (`8bd27aa`).
  - `v0.3.0` (`roomguard-esp32c5-v0.3.0.bin`, `1,468,528 B`, SHA-256 `c34decf1a2995ea12261760a84f35623c4cc65e210e3d93f03f47acfcf52dbab`, embedded `web_index_gz.hpp` `31,615 B` gzip) flashed @ `0x2000` in `7.2 s` (`1635.1 kbit/s`). Added NimBLE GATT Server (`WebBluetooth` `4f9a0001-...`), Android `Type-C` `WebUSB` (`CDC-ACM 0x303a:0x1001` + CH340 fallback), hotspot SSID `RoomGuard-192.168.4.1`, multicast `mDNS` (`rg.local` / `roomguard.local` / `sao.local`), and HTTP `Host` normalization. Office live verification (`96` active radios: `a24: 26, a5: 32, able: 38`): `ble_gatt: true`, `f24: 275, f5: 313, ble: 549`, **`review: 0, alert: 0`**, `scan_err: 0, dropped: 0, errors: 0`.

## [x] M3 · 10-Second Browser WebSerial Flasher (`esptool-js@0.8.0`)

- **Scope**:
  - GitHub Actions CI (`rg_core` unit tests + `node --check` + binary-free guard) and GitHub Pages deployment workflow fetching the merged release binary into same-origin `_site/firmware/`.
  - Integrated `#flashModal` in `web/index.html` using vendored `esptool-js@0.8.0` (`web/vendor/esptool-bundle.js`, lazy-loaded, MAC-masked log output, RTS `hard_reset` safe on `ESP32-C5`).
- **Hard Gate**:
  - Merged `roomguard-esp32c5-v0.1.0.bin` (`0x2000`, `--flash-size 4MB`) flashes cleanly and boots into live dual-band + BLE sweeping on real `ESP32-C5` hardware.
- **Evidence**:
  - Flashed `firmware/dist/roomguard-esp32c5-v0.1.0.bin` (`1,235,664 B`, SHA-256 `bb65aa84824b4cf7771de5644f6760b5c79a5e667bdc8029d4d8685d85d6035d`) @ `0x2000` on `/dev/cu.usbmodem1101` in `6.1 s` (`1631.8 kbit/s`), hash verified & RTS reset clean.
  - Post-flash serial verification (cycles 8–10, `~3.26 s`/cycle): `f24: 21 → 30`, `f5: 119 → 135`, `ble: 130 → 166`, `active: 30` (`a24: 2, a5: 20, able: 8`), `dropped: 0`, `errors: 0`.

## [ ] M4 · Real Room Detection Accuracy & False-Positive Calibration

- **Scope**:
  - Bench-test against controlled targets (user's phone 2.4G & 5G hotspots, active video upload stream, real BLE tracker/tag) and calibrate thresholds & Geiger response curve.
  - Verify zero-crash stability over 30-minute run & measure current draw / power-bank runtime note.
  - Document honest detection rates and false-positive cases in `README`.
- **Hard Gate**:
  - Controlled targets reliably flagged with clear band badges & smooth Geiger homing; ordinary background traffic stays low-noise.
- **Evidence**: _Pending_

## [ ] M5 · 12-Second Viral Hotel-Room Demo & Public Launch

- **Scope**:
  - Record an authentic **12-second handheld real-room demo** (dim room -> walk closer to test camera/hotspot -> radar spikes red on **5 GHz** + Geiger beep accelerates -> reveal target!).
  - Prepare crisp `1280×640` GitHub Social Preview, ¥15–¥45 BOM table, `CONTRIBUTING.md` (OUI / board PR template), and launch across GitHub / Show HN / Reddit (`r/esp32`, `r/privacy`, `r/travel`) / Douyin / Bilibili.
- **Hard Gate**:
  - Clean Git repo (`< 5 MB`), zero real MACs/SSIDs/captures anywhere in history, green CI across all target boards, published release binaries + live WebSerial flasher page.
- **Evidence**: _Pending_
