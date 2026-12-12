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
| 整板仿真内核 | `03_tools/cyberpet_digital_twin/board_twin.py` | 仿真 TG28 PMIC、QMI8658A IMU、DPS368 气压计、SHT40、ATGM336H GNSS+示例校园 16 顶点围栏、CST820 触摸、DLDO1 马达、WS2812、Wi-Fi prio 0..3 与 A2DP |
| HTTP REST API | `03_tools/cyberpet_digital_twin/twin_api.py` | 标准库零依赖 REST 服务（`POST /v1/twin/session` 等 7 路由） |
| CLI 入口 | `03_tools/cyberpet_digital_twin/twin_cli.py` | 一键加载技能、注入刺激并导出 PNG/JSON |
| 1:1 渲染自检引擎 | `03_tools/loc_relay_server/ai_twin_sim.py` | 复用的 `#080B12` `R=112` 遮罩渲染与几何/像素自检器 |

---

## 二、标准闭环工作流（Agent 执行顺序）

1. **启动孪生服务或 Python 会话**
   - 启动服务：`python 03_tools/cyberpet_digital_twin/twin_api.py --host 127.0.0.1 --port 8765`
   - 创建会话：`POST /v1/twin/session` → 获得 `session_id`

2. **加载 DSL 2.0 微技能**
   - `POST /v1/twin/{id}/load_skill` 传入 `{"format": "cpet-dsl", "version": 2, "name": "...", "state": {...}, "events": {...}, "elements": [...]}`
   - 加载后确认 `imu.imu_fast == true`（`20Hz` 按需高速门控已自动打开）

3. **注入真实物理刺激（可组合）**
   - 摇晃：`POST /v1/twin/{id}/input` `{"type": "shake"}`（验证 `imu.shaking == true` 1.2s 锁存、马达 `motor.events` 记录、骰子/状态变更）
   - 触摸：`POST /v1/twin/{id}/input` `{"type": "tap", "x": 205, "y": 348}` 或 `{"type": "swipe", "direction": "left"}`
   - 气压楼层：`POST /v1/twin/{id}/sensors` `{"calibrate_floor": 1}` 后再注入目标层气压 `{"pressure_hpa": ...}`
   - 校园 GPS：`POST /v1/twin/{id}/sensors` `{"fix": true, "lat": 30.00090, "lon": 120.00192}`
   - 推进时钟：`POST /v1/twin/{id}/step` `{"dt_ms": 1300}`（验证 `shaking` 1.2s 自动解除与 `on_tick`）

4. **导出画面与联合审图（Visual + Safety Audit）**
   - 抓取真实屏幕 PNG：`GET /v1/twin/{id}/frame.png`（严格 `410×502`，四角 `R=112` 黑区遮罩，用图像查看器确认无文字重叠、无撞圆角、对比度清晰）
   - 获取全板体检 JSON：`GET /v1/twin/{id}/inspect`
     - **视觉验收门**：`visual_critique.passed == true` 且 `visual_critique.score >= 85`（无 `corner_clip` / `overlap` / `low_contrast` / `no_visual_change`）
     - **硬件安全门**：`security_violations` 为空、`pmic.dcdc1_mv <= 3400`、`pmic.bus_release_safe == true`

5. **迭代修正直到全项 PASS**
   - 若 `visual_critique.issues` 非空，按 `visual_critique.hints` 收紧安全区（顶部/底部 `x=64..346`，中间主卡片 `x=24..386, y=54..400`）、拉开元素纵向间距（≥12px）或补充事件变量绑定，重新 `load_skill` 并复测，直至 `passed == true` 且 `security_violations == []`。

---

## 三、严守硬件安全红线

- **PMIC (TG28)**：严禁写 `0x22/0x23`（关机控制）与 `0x61~0x68`（充电参数）；`REG82` 硬钳位 `<= 0x13`（`3400mV`），LDO `<= 0x1E`。
- **关机总线顺序**：`KEY1` 长按 `>= 2000ms` 触发 `L4_OFF` 时，必须先浮空 LCD QSPI / I2S 与 6 根跨域 HSPI 引脚，再切断外设 LDO / PICO 电源 / DCDC1，杜绝经未供电器件 ESD 二极管倒灌。
- **DPS368 气压脏值**：`rawP == 0` 或 `-8388608` 必须被守卫拒收并保留上一有效气压，防止楼层跳变误判。
- **无物理喇叭**：`audio.has_speaker == false`，所有声音仅经蓝牙 `A2DP` 输出。
