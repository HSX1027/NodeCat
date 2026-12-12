# 节点猫 · NodeCat (`CyberPet rev A3` 开源软件版)

> **一部开源双 ESP32 架构的掌上电子小猫与硬件级 AI 自编程实验平台（带全板软硬件数字孪生）。**  
> **An open-source dual-ESP32 pocket cyber-pet & hardware-sandboxed AI self-programming platform with a full-board digital twin.**

---

## 中文简介 / Overview (ZH)

**节点猫（NodeCat / CyberPet）** 是一个围绕 **“AI 不仅是对话窗口，还能直接在物理设备上创造与运行交互微技能”** 设计的手持双芯终端（主脑 `ESP32-S3R8` + 无线协处理器 `ESP32-PICO-MINI-02`）。相比传统依赖手机 App 或云端串流的桌面摆件，节点猫在本地固件底座中集成了受限沙箱虚拟机、异形 AMOLED UI 引擎、离线输入法与后量子混合端到端加密寻伴能力，并配套宿主机全板软硬件数字孪生仿真器。

### 核心技术亮点（基于当前 `rev A3` 源码与硬件设计）

1. **双 MCU 职责隔离 + 40 MHz 高速 HSPI 链路**
   - **主脑 (`ESP32-S3R8`, 240 MHz, 8 MB Octal PSRAM, 32 MB Flash)**：负责 `LVGL 8.4` 界面渲染、T9/全键盘中文输入法（`CPPY`/`CPDC` 分区词库）、双核音频解码（`minimp3`）、本地记忆与规则/DSL 沙箱执行。
   - **网关 (`ESP32-PICO-MINI-02`)**：承担 `esp_wifi` STA 联网与 SoftAP 配网（支持多 Wi-Fi 优先级：`0=学校网 / 1=手机热点 / 2=家中 Wi-Fi / 3=自定义`）、HTTPS `esp_http_client` 代理（内置根证书包）、经典蓝牙 A2DP 耳机输出、BLE HID 以及多传感器采集。
   - **双芯通信**：全双工 **40 MHz HSPI**（协议单一真源 [`hspi_protocol.h`](02_firmware/shared_protocol/hspi_protocol.h)），单帧 MTU 2048 B，支持 `READ_NET_RESP_CHUNK (0x27)` **16 KB 响应分片**与跨芯片引脚高阻断电保护（防倒灌）。

2. **410×502 `R=112 px` 异形 AMOLED 无撕裂双缓冲与设计系统**
   - 适配 **2.06" 410×502 QSPI AMOLED (`CO5300`)**，8 MB Octal PSRAM 双缓冲配合 `16 ms`（~60 Hz）刷新周期；LVGL 动态内存池统一路由至 PSRAM 以保护内部 DRAM（实测内部 RAM 余量 `free_int ≈ 108 KB`）。
   - 针对盖板物理 **R=112 px 大圆角** 建立统一安全区设计系统（`ui_theme_ds`：顶部安全导航条锁在 `x=64..346, y=16..46`，卡片宽度 `366 px`），配备宿主机离屏预览渲染器（`03_tools/ui_preview`）逐像素对齐外形遮罩。

3. **原生 AI 自编程基座与云端孪生视觉闭环路线（V2 演进中）**
   - **板端现行底座**：支持 `v1` 事件规则引擎（`io_engine`）、`v2` 栈式受限沙箱虚拟机（`SandboxVM`，定长指令/栈/步数预算，禁指针、禁底层 GPIO/射频逃逸）、`.cpelf` PSRAM 可重定位插件加载器（`64 KB` 沙箱上限与 12 个系统调用白名单）以及错题自修管线（`build_pipeline` + `.cpskill` 设备签名包）。
   - **V2 演进架构（Twin-Sim VLM Loop）**：正在推进由“板侧发起 1 次构建任务 → 云端 `410×502 R=112` 1:1 孪生渲染器输出多态帧 → 多模态 VLM 视觉验收并带批注自修（2~3 轮）→ 仅下发 `2~12 KB` 精简成品包”的视觉自调优闭环。

4. **E2EE + 后量子混合加密寻伴 & 离线楼栋气压定位**
   - **寻伴中继零明文设计**：中继服务端（`03_tools/loc_relay_server/`）支持 `X25519` + `ML-KEM-512`（Kyber512 混合密钥封装）+ `AES-256-GCM`；服务端不掌握设备间对称密钥，且默认拒绝明文位置上报。
   - **校内轻量定位**：内置离线围栏/楼栋多边形判定（`campus_map`）与 `DPS368` 气压差楼层估算（不依赖持续公网地图切片）。
   - **Mobile Portal 远程窗口（Phase 1）**：基于 `portal.db` 的轻量 Web/PWA 窗口，支持本体/窗口状态解耦、打碟期间 (`DJ_BUSY`) 自动回复且不唤醒射频、离线消息游标防丢与远程安全配网。

### 开源目录范围与双平台分工（GitHub 软件仓 × 立创 OSHWHub 硬件仓）

> **开源拆分说明（立创星火计划）**：本 GitHub 仓库**仅开源固件与宿主/服务端软件（`02_firmware/` + `03_tools/`）**；完整的电路原理图、PCB 版图、投板 BOM/CPL 与机械结构 STEP（原 `01_hardware/`）另行发布于 **立创开源硬件平台（OSHWHub）**，不在本 GitHub 软件仓库内直接分发。

| 目录 | 说明 | 位置 / 构建目标 |
|---|---|---|
| `02_firmware/shared_protocol/` | S3 与 PICO 共用的 `hspi_protocol.h` 与 `gnss_parse.h` 单一真源 | 嵌入式协议接口 |
| `02_firmware/S3/` | ESP32-S3 主脑固件（ESP-IDF，含 `cpet_app`、LVGL 8.4 UI、宿主测试与分区表） | `ESP32-S3R8`（32 MB Flash + 8 MB Octal PSRAM） |
| `02_firmware/PICO/` | ESP32-PICO 网关固件（Wi-Fi/HTTPS 代理、HSPI 从机、A2DP/HID、I2C 传感器、GNSS） | `ESP32-PICO-MINI-02` |
| `03_tools/loc_relay_server/` | E2EE 寻伴中继、Mobile Portal PWA（`portal.py`）与云端 Twin-Sim VLM 工厂（`ai_twin_sim.py` / `ai_factory_v2.py`） | PC / Linux 云主机 |
| `03_tools/cyberpet_digital_twin/` | **全板软硬件数字孪生（[`board_twin.py`](03_tools/cyberpet_digital_twin/board_twin.py)、REST API [`twin_api.py`](03_tools/cyberpet_digital_twin/twin_api.py)、CLI 与 AI Agent [`SKILL.md`](03_tools/cyberpet_digital_twin/SKILL.md)）** | 免烧录宿主 VibeCoding |
| `03_tools/ui_preview/`、`font_gen/`、`dict_gen/` | 410×502 `R=112` 离屏预览工具、字库/词库生成脚本 | 宿主开发机（Python） |

### 已知硬件边界与当前局限（客观披露）

- **无本地扬声器与无源蜂鸣器**：`rev A3` 机身没有任何外放喇叭或蜂鸣器；所有语音/音乐经 **蓝牙 A2DP 耳机** 输出，机身仅保留一颗 DLDO1 扁平震动马达（旧规则中的 `beep` 别名在底层会被映射为震动并忽略频率）。
- **无硬件 GPU 模糊**：受限 MCU 算力，不使用实时高斯模糊，透明玻璃态通过固定色阶与半透遮罩模拟。
- **内部 SRAM 紧凑**：S3 运行蓝牙/HSPI/LVGL 期间内部 DRAM 余量约 `108 KB`，新增功能需严格将大数组与动态 UI 对象置于 PSRAM 或静态池。
- **固件与工具链注意**：仓库历史文档曾同时使用过 ESP-IDF `5.3.2`（PICO 当前 lock）与 `5.5.3`（S3 当前 lock），首次构建前请核对各自工程的 `dependencies.lock` 与组件路径说明（见 `OPEN_SOURCE_MANIFEST.md`）。

---

## English Overview

**NodeCat (节点猫 / CyberPet `rev A3`)** is an open-source, dual-ESP32 pocket cyber-pet designed around **on-device, sandboxed AI self-programming**. Instead of acting merely as a thin voice/chat dongle, the handheld runs a deterministic execution core, a rounded-corner AMOLED UI framework, an offline T9/pinyin input method, and post-quantum hybrid encrypted friend-finding directly on constrained embedded hardware — paired with a host-side full-board hardware/UI digital twin (`03_tools/cyberpet_digital_twin/`).

### Key Engineering Highlights

- **Dual-MCU Split Architecture over 40 MHz HSPI**:
  - **Main Brain (`ESP32-S3R8`, 240 MHz dual-core, 8 MB Octal PSRAM, 32 MB Flash)**: Drives the `LVGL 8.4` UI, offline CJK font (`font16.cpft`/CPFN) & T9/pinyin dictionary, dual-core `minimp3` decoding, local persistent memory (`/ailib`), and the sandboxed skill VM.
  - **Wireless Gateway (`ESP32-PICO-MINI-02`)**: Handles Wi-Fi STA/SoftAP provisioning, TLS-verified HTTPS proxy (`esp_http_client`), Bluetooth Classic A2DP headphone audio, BLE HID, GNSS parsing, and I2C environmental/IMU sensors.
  - **Link Protocol**: Shared single-source header (`02_firmware/shared_protocol/hspi_protocol.h`) over 40 MHz full-duplex HSPI with 2048 B frames, 16 KB response chunking (`READ_NET_RESP_CHUNK 0x27`), and cross-domain GPIO floating before power-down.
- **`410×502` (`R=112 px`) Rounded AMOLED UI Design System**:
  - PSRAM double-buffered `CO5300` QSPI AMOLED (~60 Hz refresh target) with custom PSRAM-first LVGL memory hooks to protect the ~108 KB internal DRAM headroom.
  - Physical corner mask geometry (`R=112 px`) enforced across both firmware (`ui_theme_ds.h`) and host-side preview tools (`03_tools/ui_preview`).
- **On-Device AI Self-Programming & Cloud Twin-Sim VLM Roadmap**:
  - Current firmware executes declarative `v1` trigger/action rules (`io_engine`), stack-based `SandboxVM` bytecode with hard instruction/vibration/memory bounds, PSRAM `.cpelf` relocatable plugins (`64 KB` cap, 12-syscall whitelist), and iterative compiler-assisted repair (`build_pipeline`).
  - Planned V2 upgrades the UI stage to a declarative widget tree + event bindings, paired with a cloud 1:1 `410×502 R=112` twin renderer and multimodal VLM critic loop that delivers verified `2~12 KB` skill bundles to the device.
- **Hybrid E2EE + PQC Friend Relay, Mobile Portal & Twin-Sim Backend**:
  - `03_tools/loc_relay_server/` combines an `X25519` + `ML-KEM-512` + `AES-256-GCM` friend relay (server stores zero plaintext peer locations), an SQLite-backed Mobile Portal PWA (`portal.py`) with `DJ_BUSY` radio-quiet auto-replies and cursor-acked message sync, and the `410×502 R=112` Twin-Sim + VLM repair server (`ai_twin_sim.py` / `ai_factory_v2.py`).

### Repository Scope (Software on GitHub / Hardware on OSHWHub)

- **GitHub (this repository)**: Hosts **software only** — `02_firmware/` (`shared_protocol/`, `S3/`, `PICO/`) and `03_tools/` (`loc_relay_server/`, `cyberpet_digital_twin/` incl. `SKILL.md`, `ui_preview/`, `font_gen/`, `dict_gen/`).
- **LCSC OSHWHub (Spark Plan / 立创星火计划)**: Full hardware schematics, PCB layout, BOM/CPL, and mechanical STEP files (`01_hardware/`) are published separately on **OSHWHub** rather than in this GitHub repo.

### Known Hardware Limitations (Honest Disclosure)

- **No Built-in Speaker or Buzzer**: Audio output is exclusively via Bluetooth A2DP headphones; tactile feedback uses a single vibration motor (`beep` legacy actions map to vibration).
- **Tight Internal DRAM (~108 KB free on S3)**: Buffers and dynamic LVGL allocations must target Octal PSRAM.
- **Work-in-Progress Areas**: Native AI UI V2 (Cloud Twin-Sim + VLM Loop) and S3 firmware integration for Mobile Portal Phase 2 remain under active integration.
