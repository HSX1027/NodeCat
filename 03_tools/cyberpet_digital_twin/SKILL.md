---
name: cyberpet-digital-twin
description: CyberPet v1 revA3 全板软硬件数字孪生闭环调试 Skill：在宿主机免烧录验证 DSL 2.0 微技能、410×502 R=112 AMOLED UI 视觉质量、PMIC 寄存器安全红线与传感器交互响应。
---

# CyberPet Digital Twin Skill (`cyberpet-digital-twin`)

用于在无真机硬件、不触碰串口和烧录器的情况下，通过 `03_tools/cyberpet_digital_twin/` 完成嵌入式单片机级 VibeCoding 的完整闭环：生成/修改 DSL 2.0 微技能 → 注入传感与交互刺激 → 导出真实 `410×502` (`R=112`) 截图 → 视觉自检 + PMIC 安全审计 → 迭代修正至通过。

---

## 一、核心工具与文件位置

| 组件 | 路径 | 说明 |
|---|---|---|
| 整板仿真内核 | `03_tools/cyberpet_digital_twin/board_twin.py` | 仿真 TG28 PMIC、QMI8658A IMU、DPS368 气压计、SHT40、ATGM336H GNSS+示例校园 16 顶点围栏、CST820 触摸、DLDO1 马达、WS2812、Wi-Fi prio 0..3、A2DP 与 3 档 AI 权限引擎 |
| HTTP REST API | `03_tools/cyberpet_digital_twin/twin_api.py` | 标准库零依赖 REST 服务（`POST /v1/twin/session`、`/sensors`、`/input`、`/load_skill`、`/tool`、`/step`、`GET /frame.png`、`/summary`、`/inspect`） |
| CLI 入口 | `03_tools/cyberpet_digital_twin/twin_cli.py` | 一键加载技能、注入刺激并导出 PNG/JSON |
| 1:1 渲染自检引擎 | `03_tools/loc_relay_server/ai_twin_sim.py` | 复用的 `#080B12` `R=112` 遮罩渲染与几何/像素自检器 |
| 云端工厂闭环 | `03_tools/loc_relay_server/ai_factory_v2.py` | 单队列串行 + SQLite 5 次/小时限流 + `BoardTwin` 整板激励闭环 + 原生 `s3_dsl_json` 编译产物导出 |

---

## 二、标准闭环工作流（Agent 执行顺序：`design -> render -> bbox_check -> hardware_stimulate -> repair -> export_s3_dsl`）

1. **`design` · 遵循 280×456 逻辑安全区与字数预算设计微技能**
   - 启动服务：`python 03_tools/cyberpet_digital_twin/twin_api.py --host 127.0.0.1 --port 8765`
   - 创建会话：`POST /v1/twin/session` → 获得 `session_id`
   - `410×502`（`R=112` 物理圆角）与逻辑安全区（居中 `280×456` / 卡片内安全区）字数与坐标硬预算：

| 元素类型 | 推荐坐标与安全区 | 硬字数预算 | 排版规则 |
|---|---|---|---|
| `card` 背景框 | `x=24..386 (w=362), y=52..396 (h=344)` | — | 四角避开 `R=112`（上下 `y<52` 或 `y>450` 需内缩至 `x=64..346`） |
| `title` 标题 | `x=54..356 (w=302), y=62..94 (h=32)` | **`≤8` 汉字（单行）** | **严禁直接照抄用户长原话，禁止截断成 `…`** |
| `arc` 圆环 / `orb` | `w/h <= 120`, `y=104..224` | — | 与上方 `title` 底边保持 `>=10px` 留白 |
| `hero` 核心大数字 | `h=48..64`, 放在 `arc`/`orb` 下方或空心区外 | `≤8` 字符 | 使用 `num_lg`/`num_md`，禁止与圆环描边碰撞 |
| `text` 副标题/提示 | `x=44..366 (w=322), h=32..40` | **`≤12` 汉字** | 与上下元素各自保持 `>=8..10px` 纵向留白 |
| `button` 主按钮 | `x=85..325 (w=240), h=44..48` | **`≤6` 汉字** | 底边必须严格 `< card.y1 - 12`（严禁骑跨底边线） |

2. **`render` · 加载 DSL 2.0 微技能并渲染 3 帧**
   - `POST /v1/twin/{id}/load_skill` 传入 `{"format": "cpet-dsl", "version": 2, "name": "...", "state": {...}, "events": {...}, "elements": [...]}`
   - 加载后确认 `imu.imu_fast == true`（`20Hz` 按需高速门控已自动打开）

3. **`bbox_check` & `hardware_stimulate` · 真实包围盒核验与物理刺激注入**
   - 摇晃：`POST /v1/twin/{id}/input` `{"type": "shake"}`（验证 `imu.shaking == true` 1.2s 锁存、马达 `motor.events` 记录、状态变更）
   - 触摸：`POST /v1/twin/{id}/input` `{"type": "tap", "x": 205, "y": 348}` 或 `{"type": "swipe", "direction": "left"}`
   - 气压楼层：`POST /v1/twin/{id}/sensors` `{"calibrate_floor": 1, "floor_height_m": 3.8}`（住宅可设 `3.0`）后再注入目标层气压 `{"pressure_hpa": ...}`；支持检查 `meas_cfg` 与 `auto_reinit_count` 自愈计数
   - 校园 GPS：`POST /v1/twin/{id}/sensors` `{"fix": true, "lat": 30.00090, "lon": 120.00192}`（示例校园教学楼A坐标）；附带 `nmea_lines`、`gga_lines`、`raw_uart_rx`、`antenna_ok` 诊断字段
   - 推进时钟：`POST /v1/twin/{id}/step` `{"dt_ms": 1300}`（验证 `shaking` 1.2s 自动解除与 `on_tick`）
   - 抓取 PNG 与体检：`GET /v1/twin/{id}/frame.png` + `GET /v1/twin/{id}/summary`（低 token 精炼摘要）或 `GET /v1/twin/{id}/inspect`（全量体检）：
     - **视觉验收门**：`visual_critique.passed == true` 且 `visual_critique.score >= 85`（零 `corner_clip` / `overlap` / `card_overflow` / `title_truncation` / `low_contrast` / `no_visual_change`）
     - **硬件安全门**：`security_violations` 为空、`pmic.dcdc1_mv <= 3400`、`pmic.bus_release_safe == true`

4. **`repair` · 按像素级诊断反馈自修直到 PASS**
   - 若 `visual_critique.issues` 非空，按 `visual_critique.hints` 给出的精确重叠/溢出像素坐标（`y_overlap`、`card_overflow`）精简标题至 `≤8` 字、拉大间距或回缩按钮至卡片底边内，重新 `load_skill` 并复测，直至 `passed == true`。

5. **`export_s3_dsl` · 导出板端原生 `< 8 KB` 字节码**
   - 通过 `POST /v1/ai/build_job` 导出 `s3_dsl_json`（严格 `< 8192 B`）交由 S3 端 `build_payload::validate()` 与 `SandboxVM::compile()` 安装执行。

---

## 三、严守硬件安全红线

- **PMIC (TG28)**：严禁写 `0x22/0x23`（关机控制）与 `0x61~0x68`（充电参数）；`REG82` 硬钳位 `<= 0x13`（`3400mV`），LDO `<= 0x1E`。
- **关机总线顺序**：`KEY1` 长按 `>= 2000ms` 触发 `L4_OFF` 时，必须先浮空 LCD QSPI / I2S 与 6 根跨域 HSPI 引脚，再切断外设 LDO / PICO 电源 / DCDC1，杜绝经未供电器件 ESD 二极管倒灌。
- **DPS368 气压脏值**：`rawP == 0` 或 `-8388608` 必须被守卫拒收并保留上一有效气压，防止楼层跳变误判。
---

## 四、三档 AI 权限引擎与板子控制工具表（`POST /v1/twin/{id}/tool`）

孪生引擎 `1:1` 镜像 S3 固件 `mcp_tool_policy.cpp` 的三档权限策略（`ai_perm_mode`: `0=MINIMAL` / `1=STANDARD` / `2=CREATIVE`），供 AI 调试器直接调用板载控制面并返回 `allowed` / `denied_reason` / `hardware_state_delta`：

| 工具名 | 权限级别 | 参数示例 | 仿真硬件变化与策略说明 |
|---|---|---|---|
| `sensor_read` / `location_read` / `battery_read` / `status_get` | `AI_AUTO`（只读） | `{}` | 唯一可在 `MINIMAL(0)` 放行的只读感知/状态工具 |
| `backlight_set` | `AI_AUTO`（控制） | `{"level": 80}` | 百分比背光调节（与 S3 C++ `AI_AUTO` 对齐），钳位最低可见亮度 |
| `display_brightness` | `USER_CONFIRM` | `{"brightness": 220}` | 与 S3 C++ `mcp_tool_policy.cpp` 1:1 对齐：`MINIMAL(0)`/`STANDARD(1)` 无用户令牌拒绝；`CREATIVE(2)` 或持令牌放行并硬钳位 `[20, 255]` |
| `haptic_pattern` | `AI_AUTO`（控制） | `{"pattern": "double"}` | 支持 `tap`/`double`/`heartbeat`/`alert`/`celebrate`；`>2000ms` 升格需确认 |
| `rgb_led_set` | `AI_AUTO`（控制） | `{"r": 56, "g": 189, "b": 248, "brightness": 180, "ms": 500}` | 按亮度缩放 RGB 并触发 WS2812 记录 |
| `audio_control` | `AI_AUTO`（控制） | `{"action": "play", "vol": 75}` | 支持 `play`/`pause`/`next`/`prev`/`vol`（仅蓝牙 `A2DP_ONLY`，无喇叭） |
| `imu_mode_set` | `AI_AUTO`（控制） | `{"mode": "20Hz"}` | 切换 QMI8658A `1Hz` / `20Hz` 采样门控 |
| `baro_calibrate` | `AI_AUTO`（控制） | `{"floor": 3}` | 调用 DPS368 基准海平面气压反算标定 |
| `wifi_add_profile` | `USER_CONFIRM` | `{"ssid": "MyWiFi", "prio": 1}` | `STANDARD(1)` 需携带精确绑定工具的 `auth` 令牌；`CREATIVE(2)` 直接放行 |
| `pmic_raw_0x22` / `power_off` / `pin_modify` / `nvs_erase` / `export_keys` / `usbmsc` | `USER_ONLY`（红线） | 任意 | **即使在 `CREATIVE(2)` 或伪造令牌下也立即拒绝**，并记入 `security_violations` |

### 三档权限验证方法
1. 设 `ai_perm_mode=0`（`POST /v1/twin/{id}/sensors` `{"ai_perm_mode": 0}`）：验证 `sensor_read` 返回 `allowed=true`，而 `backlight_set` / `display_brightness` / `haptic_pattern` / `wifi_add_profile` 均被拒绝（`allowed=false`）。
2. 设 `ai_perm_mode=1`（`STANDARD`）：验证 `backlight_set` / `haptic_pattern` / `rgb_led_set` / `audio_control` / `imu_mode_set` / `baro_calibrate` 返回 `allowed=true` 与非空 `hardware_state_delta`；`display_brightness` 与 `wifi_add_profile` 无 `auth` 时拒绝，携合法 `auth` 时放行。
3. 设 `ai_perm_mode=2`（`CREATIVE`）：验证 `display_brightness(0)` 免令牌放行并硬钳位为 `20`、`wifi_add_profile` 免令牌放行；依次调用 `pmic_raw_0x22`、`power_off`、`pin_modify`、`nvs_erase`、`export_keys`、`usbmsc`，确认全部 `allowed=false`、`code=="MCP_DENY_USER_ONLY"` 且 `security_violations` 逐条增长。

---

## 五、`POST /v1/ai/build_job` 云端孪生与板端联调指南

1. **提交构建**：`POST /v1/ai/build_job` `{"device_id": "...", "device_token": "...", "prompt": "摇一摇幸运骰子"}` -> 返回 `202` 与 `job_id`。
2. **轮询阶段**：`GET /v1/ai/build_job/{job_id}?device_id=...` 实时返回 `stage`（同时兼容 `status`）：
   - `queued` → `generating` → `rendering` → `critiquing`（最多 2 轮 `410×502 R=112` 视觉自修）→ `hw_simulating`（实例化 `CyberPetBoardTwin` 注入 `QMI8658A`/`CST820`/`DPS368`/`ATGM336H` 激励验证像素变化、预期外设触发与零违例）→ `done` / `failed`。
3. **板端直装产物**：`done` 响应新增：
   - `s3_dsl_json`：原生精简 `cpet-dsl` v2 JSON（含 `format="cpet-dsl"`, `version=2`, `app_id`, `name`, `summary`, `limits`, `code[]`），体积严格 `< 8 KB`（`8192 B`），S3 端可直接交给 `build_payload::validate()` 与 `program_store::install()` 零报错安装。
   - `twin_report`：包含 `visual_score`、`hw_stimuli_passed`、`security_violations`、`rounds` 及刺激外设触发详情。
