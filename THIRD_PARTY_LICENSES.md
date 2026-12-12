# CyberPet Open-Source & Third-Party Licenses

> 本文档整理本项目自身建议采用的双重开源协议选型，以及代码库内明确引用或依赖的第三方开源组件许可清单。正式对外发布前，请按所选协议在仓库根目录放置对应 `LICENSE` / `LICENSE-HW` 全文，并在 `THIRD_PARTY_NOTICES/` 或本文件保留上游版权声明。

---

## 一、本项目自身协议选型建议（GitHub 软件仓 + OSHWHub 硬件仓分平台）

> **仓库范围说明**：配合**嘉立创星火计划**双平台开源分工，**本 GitHub 仓库仅包含软件资产（`02_firmware/` + `03_tools/`）**，建议根目录放置 `Apache-2.0` `LICENSE`；详细硬件设计资产（`01_hardware/`：原理图、PCB、BOM/CPL、STEP）另行托管于 **立创开源硬件平台（OSHWHub）**，适用下表硬件协议。

| 资产范围 | 推荐协议 | 核心理由与约束说明 |
|---|---|---|
| **固件与 PC 工具链**（GitHub 仓：`02_firmware/`、`03_tools/`） | **`Apache-2.0`**（推荐）或 `MIT` | **强烈推荐 `Apache-2.0`**：① 与深度依赖的 `ESP-IDF` 生态协议完全一致，避免商业/学术二次集成摩擦；② 自带明确的**专利授权条款与专利反诉终止保护**，适合硬件产品开源；③ 允许企业/个人在保留版权声明与改动说明下自由商用或闭源衍生。 |
| **硬件原理图 / 网表 / BOM / 结构参考**（立创 OSHWHub 仓：`01_hardware/`） | **`CERN-OHL-S v2`**（强互惠，推荐）或 **`CC-BY-SA 4.0`**（通用共享署名） | **选型对比**：<br>• **`CERN-OHL-S v2`**（CERN Open Hardware Licence Strongly Reciprocal）：专为电子硬件（原理图、PCB、BOM、机械 STEP）打造，比软件类协议准确定义“设计源文件 vs 实体板卡”，要求修改该硬件并分发设计时回馈相同开源条款；<br>• **`CC-BY-SA 4.0`**：大众理解门槛最低、社区友好，适合原理图/BOM/结构参考开源与二次复刻场景（注：若允许他人改板闭源商业化，可改用 `CERN-OHL-P v2` 宽松版）。 |

---

## 二、第三方开源组件与字库/语料许可清单

> 以下清单依据 `02_firmware/S3/dependencies.lock`、`02_firmware/PICO/dependencies.lock`、`03_tools/font_gen/font_gen.py` 及第三方源码头实际核查整理。

| 组件 / 资源名称 | 用途与所在位置 | 上游版本（核查值） | 开源协议 | 合规注意事项 |
|---|---|---|---|---|
| **ESP-IDF** (Espressif IoT Development Framework) | S3 (`v5.5.3` lock) & PICO (`v5.3.2` lock) 双核操作系统与外设 SDK | `5.3.2` / `5.5.3` | **`Apache-2.0`** | 内含少量 MIT / BSD 子模块（如 lwIP、mbedTLS），发行二进制/源码时须保留 `NOTICE` |
| **LVGL** (`lvgl/lvgl`) | S3 AMOLED 图形界面库 | `v8.4.x` | **`MIT`** | 需保留 LVGL 版权与 MIT 许可声明 |
| **ArduinoJson** (`bblanchon/arduinojson`) | S3 & PICO 结构化 JSON 解析/序列化 | `7.4.3` | **`MIT`** | 保留版权与 MIT 声明 |
| **minimp3** (`lieff/minimp3`) | 单头文件 MP3 解码器（`02_firmware/S3/components/cpet_app/third_party/minimp3/minimp3.h`） | `master` snapshot | **`CC0-1.0`** (Public Domain) | 已贡献至公共领域；建议仍保留原文件头注释与来源致谢 |
| **joltwallet/littlefs** & **ARM littlefs** | S3 `/littlefs` 与 16 MB `/ailib` 掉电安全文件系统 | `1.22.3` | **`Apache-2.0`**（IDF 封装）/ **`BSD-3-Clause`**（内核） | 保留封装与底层 BSD 声明 |
| **espressif/esp_lcd_co5300** | 410×502 QSPI AMOLED 屏驱组件 | `2.2.0` | **`Apache-2.0`** | 随 IDF component manager 拉取，保留 Espressif 版权 |
| **espressif/tinyusb** & **esp_tinyusb** | S3 USB OTG / MSC / UVC 主从协议栈 | `0.21.0~6` / `1.7.6~2` | **`MIT`** (`tinyusb`) / **`Apache-2.0`** (`esp_tinyusb`) | 保留双方版权声明 |
| **Source Han Sans SC**（思源黑体） / **Noto Sans SC** | CPFN 4bpp 抗锯齿中文字库生成 & 云端孪生渲染字形 | Upstream OFL release | **`SIL OFL-1.1`** | **禁止单独售卖字体文件本身**；随固件/软件分发必须保留 OFL-1.1 许可证文本及保留字体名称声明 |
| **GNU Unifont** (`font16.cpft`) | `03_tools/font_gen/font_gen.py` 生成 16×16 备选点阵字库 | `17.0.05` | **`SIL OFL-1.1`** / **`GPLv2+ with Font Embedding Exception`** | 仓库内已附带 `03_tools/font_gen/LICENSE_UNIFONT.txt`；若以 OFL-1.1 嵌入或分发派生字库，需同步保留该许可文档与来源说明 |
| **pinyin-data** & **jieba** 词表衍生规则 | `03_tools/dict_gen/` 与 `pinyin_engine` 模糊拼音/分词基础词表参考 | Upstream | **`MIT`** | 若随仓库分发衍生词表或词典生成脚本，须在 `dict_gen` 文档中保留上游 `pinyin-data` / `jieba`（fxsjy/jieba）版权与 MIT 声明 |

---

## 三、协议兼容性核查结论

1. 若固件采用 **`Apache-2.0`**，与上述 `MIT`、`BSD-3-Clause`、`CC0-1.0`、`Apache-2.0` 组件 **全部兼容**，无 GPL 传染冲突。
2. 关于字体（`Source Han Sans SC` 与 `GNU Unifont`）：按 **`SIL OFL-1.1`** 使用并随发行包附带 `LICENSE_UNIFONT.txt` 与 OFL-1.1 原文即可合法嵌入硬件 Flash 分区与孪生渲染器，**注意不可将字体文件本身独立定价销售**。
