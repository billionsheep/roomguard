# RoomGuard Roadmap (M0 – M5)

## [ ] M0 · Pure Detection Engine (`lib/rg_core`) + Host Unit Tests
- Scaffold `platformio.ini` targeting `esp32c5`, `esp32s3`, and `xiao_esp32s3` / `xiao_esp32c3`.
- Implement pure C++ `lib/rg_core/` (zero ESP-IDF/Arduino dependency): raw 802.11 Frame Control parser, compact OUI vendor DB, hidden/keyword + video-burst risk scorer, BLE tracker parser (AirTag / Tile / SmartTag / Google FMD), persistence tracker, and EMA RSSI smoother.
- **Gate**: Host `g++/clang++` test suite passes 100% using synthetic RFC vectors (zero real MACs/SSIDs committed).

## [ ] M1 · Real Hardware Scan Firmware (`ESP32-C5` Dual-Band + `S3` / `XIAO`)
- Implement time-division radio scheduler (`2.4 GHz -> 5 GHz [C5] -> BLE`), strict passive-only mode, JSON serial telemetry, and single-target channel-lock Finder mode.
- Handle board-specific LED/buzzer/optional OLED feedback via compile-time profiles.
- **Gate**: Clean PlatformIO/ESP-IDF build for `esp32s3`, `xiao_esp32s3`/`c3`, and `esp32c5`; real serial smoke test on user's plugged-in boards capturing live 2.4 GHz + 5 GHz + BLE sweep JSON.

## [ ] M2 · Bilingual Mobile Radar UI + Geiger Proximity Tone
- Build crisp single-file gzipped HTML/SVG Radar UI (dark sci-fi yet clean consumer aesthetic, 中/EN toggle, risk cards in plain language, WebAudio rising Geiger-counter pitch on Finder lock, honest offline-camera physical checklist).
- Serve both via **USB WebSerial** (desktop live preview) and **SoftAP Captive Portal** (phone + power bank mode).
- **Gate**: Zero console errors, tested on mobile viewport + live serial replay stream.

## [ ] M3 · 10-Second Browser WebSerial Flasher (GitHub Pages)
- Package prebuilt merged firmware binaries for each supported board via CI + configure `ESP Web Tools` manifest on `docs/` (GitHub Pages) so anyone flashes in Chrome/Edge in 10 seconds.
- **Gate**: Fresh browser flash test on real `ESP32-C5` & `Seeed XIAO` / `ESP32-S3` hardware.

## [ ] M4 · Real Room Stress Test & False-Positive Tuning
- Walk-test in a real room with a known test phone hotspot (2.4G & 5G), streaming video traffic, and a known BLE tag; tune risk thresholds and Geiger response speed.
- Record honest precision/false-positive notes and battery life measurements in `README`.

## [ ] M5 · 12-Second Viral Hotel-Room Demo & Public Launch
- Shoot an authentic **12-second real handheld video** (dark room -> walk near router/camera source with radar HUD & rising Geiger beep -> reveal device & 2.4G/5G badge!).
- Add crisp `1280×640` GitHub Social Preview, hardware BOM (`¥15–¥45` Taobao/AliExpress links note), and launch to GitHub / Show HN / Reddit (`r/esp32`, `r/privacy`, `r/travel`) / Douyin / Bilibili.
