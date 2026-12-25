# RoomGuard

[简体中文](README.zh-CN.md) · [Architecture](docs/ARCHITECTURE.md) · [Roadmap](docs/ROADMAP.md)

**A ¥25 / $6 pocket privacy radar for hotels, rentals, and travel — the first consumer-friendly dual-band (2.4 GHz + 5 GHz) Wi-Fi & BLE detector for ESP32-C5, ESP32-S3, and Seeed XIAO.**

Flash it straight from your browser in 10 seconds (no Arduino IDE, no terminal). Walk around the room with your phone open to the radar HUD — spot suspicious wireless cameras (including **5 GHz** models older ESP32 tools miss) and "follow-me" Bluetooth trackers (**AirTag / Tile / SmartTag / Google Find My**), then track them down with a live **Geiger-counter proximity tone**.

> **Status**: Early architecture & M0 buildout.

## Why RoomGuard?

- **2.4 GHz + 5 GHz Dual-Band on ESP32-C5**: Legacy ESP32 / Marauder setups are blind to modern 5 GHz hidden cameras. RoomGuard adds clean time-division 2.4 + 5 GHz sweeping on `ESP32-C5` while staying fully compatible with `ESP32-S3` and `Seeed XIAO`.
- **100% Passive & Legal**: Listen-only. No deauth, no jamming, no packet injection, no hacking UI.
- **Zero-Install Phone Radar UI**: Serves a crisp bilingual radar dashboard straight from the board (or over USB WebSerial on desktop) — no app store download needed.
- **Built for Normal Humans**: Clear risk explanations, a guided "walk-and-beep" proximity finder, and an honest physical lens-check checklist for offline cameras.

## Supported Boards

| Board | Wi-Fi Scan | BLE Tracker Scan | Role |
| :--- | :---: | :---: | :--- |
| **ESP32-C5** (incl. Seeed XIAO ESP32-C5) | **2.4 GHz + 5 GHz** | BLE 5 | Flagship dual-band radar |
| **ESP32-S3** (incl. Seeed XIAO ESP32-S3) | 2.4 GHz | BLE 5 | Mainstream pocket build |
| **Seeed XIAO ESP32-C3 / C6** | 2.4 GHz | BLE 5 | Ultra-tiny keychain build |

## Honest Limitations

A passive radio scanner **cannot** detect purely offline (SD-card-only) cameras that never transmit Wi-Fi or Bluetooth. Use the built-in physical inspection checklist (lens reflection, mirror test, IR dot check) alongside RF scanning.

## License

MIT — see [LICENSE](LICENSE).
