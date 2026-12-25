# RoomGuard Architecture

## 1. System Overview

```text
┌────────────────────────────────────────────────────────────────┐
│   Browser WebSerial Flasher (GitHub Pages · ESP Web Tools)     │
│   1. Pick board (ESP32-C5 / ESP32-S3 / XIAO)  2. Click Flash   │
└───────────────────────────────┬────────────────────────────────┘
                                ▼
┌────────────────────────────────────────────────────────────────┐
│                 RoomGuard Firmware (ESP32)                     │
│  ┌──────────────────────────────────────────────────────────┐  │
│  │  lib/rg_core/  (Pure C++, 100% host-unit-testable)       │  │
│  │  - Raw 802.11 Frame Control parser (ESP32-C5 bug-safe!)  │  │
│  │  - Compact OUI vendor DB (IoT / IP-cam / router tags)    │  │
│  │  - Wi-Fi heuristic scorer (hidden SSID + video burst)    │  │
│  │  - BLE tracker parser (AirTag/FindMy/Tile/SmartTag/FMD)  │  │
│  │  - Persistence tracker (drops transient passers-by)      │  │
│  │  - EMA RSSI smoother for Geiger proximity finder         │  │
│  └──────────────────────────────────────────────────────────┘  │
│  ┌──────────────────────────────────────────────────────────┐  │
│  │  Time-Division Radio Scheduler (Single-Band Safe)        │  │
│  │   [2.4 GHz Sweep] -> [5 GHz Sweep (C5)] -> [BLE Sweep]   │  │
│  │   -> [Optional SoftAP Radar Window / USB WebSerial JSON] │  │
│  └──────────────────────────────────────────────────────────┘  │
└───────────────────────────────┬────────────────────────────────┘
                                ▼
┌────────────────────────────────────────────────────────────────┐
│       Phone / Laptop Radar HUD (Single compressed HTML)        │
│  - Live Radar rings (color-coded by risk score, 2.4G vs 5G)    │
│  - Suspicious device cards in plain Chinese / English          │
│  - Geiger Finder mode: huge RSSI bar + WebAudio rising beep    │
│  - Honest Offline-Camera Checklist (mirror / glint / IR)       │
└────────────────────────────────────────────────────────────────┘
```

## 2. Key Technical Decisions

### 2.1 Dual-Band Time-Division Hopping on ESP32-C5
Because ESP32-C5 supports **one active Wi-Fi band at a time** (and early ESP-IDF builds had `BLE + 5 GHz` coexistence instability), the scheduler runs deterministic non-overlapping slots:
- **Slot A (2.4 GHz)**: channels `1–13` (dwell `120 ms` / channel, adaptive dwell up to `400 ms` on busy channels).
- **Slot B (5 GHz, C5 only)**: common non-DFS & DFS camera/router channels (`36, 40, 44, 48, 52..144, 149, 153, 157, 161, 165`).
- **Slot C (BLE 5)**: passive advertisement scan (`3 s` burst) with Wi-Fi paused cleanly.
- **Finder Mode**: locks the radio onto the **single selected target's band & channel** (or BLE MAC) to give ultra-responsive `5 Hz` RSSI updates for the Geiger-counter walk-around sound!

### 2.2 Raw 802.11 Frame Control Parsing
Instead of trusting `wifi_promiscuous_pkt_type_t`, `rg_core` decodes:
- `type = (fc0 >> 2) & 0x03`, `subtype = (fc0 >> 4) & 0x0F`.
- Detects hidden beacons (SSID length 0 or all NUL bytes), SoftAP camera keywords (`IPC-`, `MV`, `V380`, `ESP_`, `Tuya`, `Cam`, etc.), camera-heavy OUI prefixes, and sustained uplink data-frame bursts (`ToDS` / large frame count + byte volume per rolling window).

### 2.3 BLE Follow-Me Tracker Persistence
Parses manufacturer data & service UUIDs (strictly passive):
- **Apple Find My / AirTag** (`Company ID 0x004C`, payload type `0x12`, separated-from-owner status bits)
- **Tile** (Service UUID `0xFEED` / `0xFEEC`)
- **Samsung SmartTag** (Service UUID `0xFD5A`)
- **Google Find My Device** (Service UUID `0xFE2C` / `0xFEAA` frame check)
- Scores devices by **persistence across multiple sweep cycles + RSSI stability**, separating a stationary hidden tracker or following bag tracker from a pedestrian walking past in the hallway.

### 2.4 Zero-Install Web Companion & Output Protocol
- Over **USB Serial (115200 / 921600)**: emits newline-delimited JSON (`{"type":"sweep",...}`) so the GitHub Pages **WebSerial Radar** works immediately on Chrome/Edge right after flashing!
- Over **Phone Wi-Fi (AP Captive Portal)**: hosts a minimal gzipped single-page radar UI (`RoomGuard-XXXX`) so travelers can scan rooms with just a power bank + their phone.
