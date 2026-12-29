# RoomGuard

[![CI](https://github.com/billionsheep/roomguard/actions/workflows/ci.yml/badge.svg)](https://github.com/billionsheep/roomguard/actions/workflows/ci.yml)
[![在线 10 秒直刷与仪表盘](https://img.shields.io/badge/在线体验-10秒刷机_%26_安全仪表盘-0EA5E9?logo=googlechrome&logoColor=white)](https://billionsheep.github.io/roomguard/)
[![ESP32-C5](https://img.shields.io/badge/ESP32--C5-2.4G_%2B_5G_%2B_BLE_5-1FD08E)](https://billionsheep.github.io/roomguard/)
[![License: MIT](https://img.shields.io/badge/License-MIT-F5A524)](LICENSE)

[English](README.md) · [在线 10 秒刷机与体验页](https://billionsheep.github.io/roomguard/) · [PRD 产品文档](docs/PRD.md) · [架构设计](docs/ARCHITECTURE.md) · [开发路线图](docs/ROADMAP.md) · [参与贡献](CONTRIBUTING.md)

**用一块 ¥30 左右的 `ESP32-C5` 做出装进口袋的「酒店防偷拍 & 蓝牙防跟踪隐私雷达」——打开浏览器 10 秒一键直刷固件，直接给出「安全 / 待复核 / 高危预警」的人话结论，而不是满屏看不懂的 MAC 地址。**

![RoomGuard 房间无线安全仪表盘](docs/assets/dashboard-preview.png)

## 在线 10 秒体验（零开发环境）

用 **Chrome 或 Edge** 打开 **[https://billionsheep.github.io/roomguard/](https://billionsheep.github.io/roomguard/)** · 或直接逛 **[ESP 10s 玩具工坊 (`/hub/`)](https://billionsheep.github.io/roomguard/hub/)**（支持自动识别芯片、把一块 ¥30 小板 10 秒刷成 **RoomGuard 隐私雷达** / **[martin-ger/esp32_nat_router](https://github.com/martin-ger/esp32_nat_router) 口袋旅行路由器** / **[wled/WLED](https://github.com/wled/WLED) 智能氛围灯（EUPL-1.2）**）:

- **暂时没买板子？** 点击 **「演示体验」**，一键切换 **`安全房间`** / **`2个待复核`** / **`高危偷拍+追踪器`** 三种状态，提前体验盖革声呐定位与 10 秒挥手测流向导。
- **手头已有 `ESP32-C5` 开发板？** 点击 **「一键刷入固件 (10s)」**（基于 [`esptool-js@0.8.0`](https://github.com/espressif/esptool-js)，无需装 Arduino / PlatformIO / 终端）。刷入 **`v0.3.0`** 后支持三种连接方式：
  - **蓝牙秒连（`WebBluetooth` · 安卓 Chrome / 电脑首选）**：手机 5G/Wi-Fi 全程不断网！点 **「蓝牙秒连 (不断网)」** 选 `RoomGuard` 即可。
  - **安卓 `Type-C` 一线通（`WebUSB` · 免充电宝）**：用 `C-to-C` 线直接插安卓手机给板子供电并点 **「USB / 安卓一线通」**（若个别机型锁死 USB 驱动，线留着供电、直接点蓝牙秒连）。
  - **iPhone 免装 App 兜底（Wi-Fi + `rg.local`）**：插充电宝，连热点 **`RoomGuard-192.168.4.1`**，浏览器打开 **`http://rg.local`**（走局域网组播，不会被 5G 抢走 DNS）或 **`http://192.168.4.1`**（也可用免费 Bluefy 浏览器走蓝牙）。

## 为什么和现有防偷拍仪 / 黑客脚本不一样？

| 能力 | **RoomGuard (`ESP32-C5`)** | 老款 2.4G ESP32 扫描工具 | 几十元红外/射频小红灯棒 |
| :--- | :---: | :---: | :---: |
| **5 GHz 新型隐蔽摄像头** | **支持（真双频分时巡航）** | 盲区（只能扫 2.4 GHz） | 极易误报/漏报 |
| **蓝牙防跟踪（AirTag / Tile / SmartTag / Google）** | **支持（被动解析 + 多轮持久度）** | 很少或简陋 | 不支持 |
| **普通人一眼看懂的结论仪表盘** | **支持（240° 安全/复核/高危仪表）** | 甩一堆十六进制地址 | 靠玄学闪烁 |
| **10 秒挥手流量跳变验真** | **支持（区分摄像头与待机家电）** | 不支持 | 不支持 |
| **浏览器 10 秒一键刷机** | **支持（WebSerial）** | 需敲命令行/配环境 | 无 |
| **100% 被动合法监听（无攻击功能）** | **是** | 常混入 deauth 攻击功能 | 是 |

## 真机实测表现（微雪 `ESP32-C5-WIFI6-KIT`）

已在真实 **微雪（Waveshare）`ESP32-C5-WIFI6-KIT`（`N32R8`，`rev v1.2`，32 MB Flash / 8 MB PSRAM）** 的高密度办公环境下（`96` 台活跃设备）完成 `v0.3.0` 合并发布版固件（`roomguard-esp32c5-v0.3.0.bin`，`1,468,528` 字节，偏移 `0x2000`，烧录仅 **`7.2 秒`**）验证：

- **三路直连同时在线**：`ble_gatt: true`（`WebBluetooth` 蓝牙不断网）、`WebUSB` / `WebSerial`（安卓一线通 + 电脑 USB）、以及 **`RoomGuard-192.168.4.1`** 热点 + **`mDNS`（`rg.local` / `roomguard.local` / `sao.local`）** + `Host` 归一跳转 + RFC 8910 DHCP Option 114。
- **办公室零误报实证**：`96` 台活跃设备（`2.4G: 26`、**`5G: 32`**、`BLE: 38`）→ `f24: 275`、`f5: 313`、`ble: 549`、**`review: 0`、`alert: 0`**、`scan_err: 0`、`dropped: 0`、`errors: 0`。
- **秒级锁定/解锁**：实机校验 `LOCK → UNLOCK` 立即复位，前端同步加入 0ms 乐观解锁与 3 次自动重试。

## 四重降噪与「挥手验真」

1. **距离门限过滤**：隔墙远距弱信号（`RSSI < -72 dBm`）自动折叠进背景列表，不打扰主结论。
2. **多维交叉风险打分（0–100）**：结合摄像头/IoT 厂商 OUI、隐藏热点 / 摄像头特征词、持续上行流量与近场强度，单一路由器号段绝不乱报高危。
3. **10 秒挥手测流向导**：锁定可疑目标后，前 3 秒静止记基线，后 7 秒对着目标大幅挥手。实时推流的摄像头通常出现上传带宽陡增，而路由器或待机灯泡基本平稳。
4. **BLE 追踪器持久度 + 日常设备降噪**：区分普通苹果随身设备（`0x10`/`0x07`/`0x09`）与分离态 Find My / AirTag（`0x12`）、Tile（`0xFEED`）、三星 SmartTag（`0xFD5A`）、Google Find My（`0xFE2C`），需连续多轮出现才提醒。
5. **一键内存白名单（`TRUST`）**：把自己的手机电脑一键排除，仅存于内存，断电自动清空。

## 支持的开发板与引脚

| 构建目标 (`env`) | 开发板 | Wi-Fi | 蓝牙 | 板载灯 | 按键 | 状态 |
| :--- | :--- | :---: | :---: | :---: | :---: | :--- |
| **`waveshare_esp32c5`** | 微雪 `ESP32-C5-WIFI6-KIT`（`N32R8`） | **2.4 + 5 GHz** | BLE 5 | `GPIO27`（WS2812B） | `GPIO28`（`BOOT`） | **真机实测旗舰版** |
| `xiao_esp32c5` | Seeed XIAO ESP32-C5 | **2.4 + 5 GHz** | BLE 5 | `GPIO27` | `GPIO28`（`BOOT`） | 已配置编译目标 |
| `xiao_esp32s3` | Seeed XIAO ESP32-S3 | 2.4 GHz | BLE 5 | `GPIO21` | `GPIO0`（`BOOT`） | 2.4G 兼容版 |

### 裸板脱机交互（`GPIO27` 灯语 + `GPIO28` 按键）

- **青蓝慢呼吸**：双频 + 蓝牙巡航中
- **翠绿常亮**：当前房间未见近场高危目标
- **琥珀黄呼吸闪**：存在待复核近处信号
- **警报红急闪**：检测到持续上传流特征或持续跟随的分离态蓝牙追踪器
- **短按 `BOOT`（`GPIO28`）**：锁定 / 解锁最强可疑目标，手持走动时灯闪随距离加速
- **长按 `BOOT`（`GPIO28` ≥ 1.2s）**：一键排除贴身自有设备（内存白名单）

## 本地跑单测与源码编译

```bash
# 宿主机纯 C++17 检测内核单测（无需硬件，< 1 秒）
clang++ -std=c++17 -Wall -Wextra -Werror \
  -Ilib/rg_core lib/rg_core/rg_core.cpp tests/test_rg_core.cpp \
  -o /tmp/test_rg_core && /tmp/test_rg_core

# 编译 ESP32-C5 固件（ESP-IDF 5.5.5 / PlatformIO）
pio run -e waveshare_esp32c5
```

已编译好的发布版合并固件（`roomguard-esp32c5-v0.3.0.bin`，偏移 **`0x2000`**）及 `SHA256SUMS.txt` 可在 **[Releases](https://github.com/billionsheep/roomguard/releases/tag/v0.3.0)** 下载。

## 路线图

- [x] **M0** · 纯 C++17 检测内核 `lib/rg_core` 与宿主机单元测试
- [x] **M1** · 微雪 `ESP32-C5` 分时双频 + BLE 真实被动监听固件
- [x] **M2** · 240° 房间安全结论仪表盘 + 10 秒挥手验真向导（USB WebSerial **+ `RoomGuard-XXXX` 手机热点免装 App 门户**）
- [x] **M3** · 浏览器 10 秒一键直刷固件（`esptool-js@0.8.0`）+ GitHub Pages 自动部署
- [ ] **M4** · 受控实测准确率与误报率标定（30 分钟稳定性长跑）
- [ ] **M5** · 酒店实拍 12 秒演示视频与外壳/BOM 社区扩展

## 合规安全红线与诚实边界

- **100% 被动合法监听**：绝不包含 deauth 断网攻击、干扰、发包注入、伪造热点或凭据嗅探。
- **不保存、不泄露他人隐私**：设备端与网页刷机日志均默认遮蔽中间 MAC 地址（`AA:BB:CC:**:**:DD`），不落盘任何他人地址或 Wi-Fi 名称。
- **诚实说明检测边界**：任何无线电检测器都**无法发现纯离线插 SD 卡、不发射无线信号的针孔镜头**。请务必配合仪表盘内置的「60 秒离线镜头物理排查清单」（关灯红外点、手电筒反光、镜面指尖测试）一同使用。

## 参与贡献

新增一个摄像头厂商 OUI、热点特征词、新开发板引脚或翻译只需 5 分钟，欢迎查看 [CONTRIBUTING.md](CONTRIBUTING.md)。

## 许可证

MIT — 详见 [LICENSE](LICENSE)。网页直刷引擎 `web/vendor/esptool-bundle.js` 来自 [`esptool-js`](https://github.com/espressif/esptool-js)（Apache-2.0，见 `web/vendor/LICENSE.esptool-js`）。
