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

## [ ] M0 · Repo Scaffold, `platformio.ini` & Pure Detection Core (`lib/rg_core`)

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
  - Clean `pio run -e waveshare_esp32c5` firmware compilation check.
- **Evidence**: _Pending_

## [ ] M1 · Live Dual-Band Passive Radio Firmware on Real `ESP32-C5`

- **Scope**:
  - Implement time-division radio scheduler (`2.4 GHz ch 1-13 -> 5 GHz ch 36-165 -> BLE 5 passive sweep`) avoiding concurrent `5 GHz + BLE` instability.
  - Emit structured newline-delimited JSON telemetry over USB-Serial/JTAG (`sweep`, `device`, `alert`, `heartbeat`, `band`).
  - Support live serial commands: `PAUSE`, `RESUME`, `LOCK <id>` (locks single band/channel or BLE MAC at `5 Hz` for Geiger Finder), `UNLOCK`, `MODE <scan|ap>`.
  - Implement Waveshare `GPIO27` WS2812B 4-state LED feedback (cyan breathing / green clear / amber review / red alert + Geiger flash) and `GPIO28` BOOT button (short-press lock/unlock target, long-press 2s toggle SoftAP).
- **Hard Gate**:
  - Flash directly to connected Waveshare `ESP32-C5-WIFI6-KIT (N32R8, rev v1.2, 32 MB)` via `pio run -e waveshare_esp32c5 -t upload`.
  - Capture real live JSON confirming **both 2.4 GHz and 5 GHz Wi-Fi frames + BLE advertisements** observed, zero panics / watchdog resets during 3-minute continuous sweep.
- **Evidence**: _Pending_

## [ ] M2 · Bilingual Mobile Radar UI + Geiger Counter Proximity Mode

- **Scope**:
  - Build a crisp, zero-dependency, single-file gzipped HTML/SVG/WebAudio UI (`web/radar.html`) following the 3-mode UX in [PRD.md](PRD.md):
    - Bilingual **中 / EN** toggle and 1-tap **"Trust My Devices"** RAM baseline filter.
    - Animated concentric radar canvas separating **2.4 GHz**, **5 GHz**, and **BLE Tracker** blips with risk colors.
    - Plain-language suspicious device cards ("Why flagged" + vendor + band + persistence).
    - **Geiger Finder Mode**: locks onto a target, renders huge real-time RSSI bar + WebAudio sonar beep whose pitch and cadence accelerate as you approach.
    - **Offline-Camera Physical Checklist**: honest mirror / lens-glint / IR-dot walkthrough.
  - Dual transport: **USB WebSerial** (plug into Mac/PC Chrome & see radar instantly) + **SoftAP Captive Portal** (`RoomGuard-XXXX`, use with phone + power bank in a hotel room).
- **Hard Gate**:
  - Verified on both live USB WebSerial stream from `ESP32-C5` and phone browser via SoftAP with zero console errors.
- **Evidence**: _Pending_

## [ ] M3 · 10-Second Browser WebSerial Flasher (`ESP Web Tools`)

- **Scope**:
  - GitHub Actions workflow compiling merged release binaries (`esp32c5`, `xiao_esp32c5`, `xiao_esp32s3`) with SHA-256 manifests.
  - Clean GitHub Pages site hosting **1-click Flash + Live WebSerial Radar** (users plug in board -> click Flash -> done in ~10s, zero IDE/terminal!).
- **Hard Gate**:
  - Real clean browser re-flash test on the `ESP32-C5` board from scratch, followed immediately by live dual-band radar sweep.
- **Evidence**: _Pending_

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
