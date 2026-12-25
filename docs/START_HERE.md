# RoomGuard — 硬件实测基线与给 GPT / 续跑的开工指令

新独立仓库已完成初始化并探测到真实 `ESP32-C5` 硬件：
- 本地目录：`/Users/moon/Workspace/projects/roomguard`
- Git 远端：待你确认名称后新建公开仓（开发期可先 `roomguard` 私有备份，M5 首发公开）

## 开工指令（无论在本对话继续，还是发给 Codex/GPT，均适用）

```text
接手 /Users/moon/Workspace/projects/roomguard。
先完整阅读 AGENTS.md、docs/ARCHITECTURE.md 和 docs/ROADMAP.md。
严格遵守三条红线：
1. 100% 被动合法监听（严禁 deauth、干扰、发包注入、伪造 AP 或抓凭据）。
2. 严禁把本机真实板卡 MAC、周围真实 SSID/BSSID 或 .pcap 日志提交进 Git。
3. 遵循 ESP32-C5 单活动频段限制（分时 2.4G -> 5G -> BLE 切换）与原始 802.11 Frame Control 位解析。

本机已连接真实硬件 ESP32-C5 (rev v1.2, 32 MB Flash, /dev/cu.usbmodem1101)，~/.platformio/packages 中已就绪 ESP-IDF 5.5.5 与 esptool v5.3.0。
按 docs/ROADMAP.md 从 M0 -> M1 扎实推进：先完成纯 C++ 检测引擎 lib/rg_core 与宿主机单元测试，再编译并真实烧录至 /dev/cu.usbmodem1101 实测输出 2.4G + 5G + BLE 扫描 JSON；每完成一个里程碑更新 Evidence 并做干净的原子 git commit。
```
