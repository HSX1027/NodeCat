#!/usr/bin/env python3
"""
CyberPet 全板软硬件数字孪生端到端自动化测试 (test_digital_twin.py)。
覆盖：
  1. PMIC TG28 红线拦截 (0x22/0x23/0x61-0x68) 与 REG82 <= 3400mV 硬钳位；
  2. KEY1 短按/长按与 2.0s 安全关机 L4_OFF（含 QSPI/I2S/HSPI 跨域浮空先后顺序验证）；
  3. IMU (QMI8658A) 1Hz/20Hz 门控、摇晃触发骰子 DSL 技能 + DLDO1 马达日志 + 1.2s 锁存清除；
  4. DPS368 rawP==0 / -8388608 防脏值守卫 + calibrate_floor 气压楼层估算 + 示例校园 16 顶点围栏；
  5. Wi-Fi prio 0..3 选网、CST820 触摸与 A2DP 音频边界；
  6. twin_api.py 全 7 条 HTTP 路由、真实 410x502 R=112 PNG 输出与视觉自检验收；
  7. twin_cli.py 命令行离线导出验证。
"""

import io
import json
import os
import subprocess
import sys
import tempfile
import threading
import urllib.error
import urllib.request

from PIL import Image

CUR_DIR = os.path.dirname(os.path.abspath(__file__))
if CUR_DIR not in sys.path:
    sys.path.insert(0, CUR_DIR)

from board_twin import CyberPetBoardTwin  # noqa: E402
from twin_api import create_twin_server  # noqa: E402
from twin_cli import DEMO_DICE_SKILL  # noqa: E402


def http_req(base_url, method, path, body=None):
    hdrs = {}
    data = None
    if body is not None:
        data = json.dumps(body, ensure_ascii=False).encode("utf-8")
        hdrs["Content-Type"] = "application/json"
    req = urllib.request.Request(base_url + path, data=data, headers=hdrs, method=method)
    try:
        with urllib.request.urlopen(req, timeout=8) as resp:
            return resp.status, dict(resp.headers), resp.read()
    except urllib.error.HTTPError as e:
        return e.code, dict(e.headers), e.read()


def main():
    passed = 0
    failed = 0

    def check(cond, name):
        nonlocal passed, failed
        if cond:
            passed += 1
            print("  [PASS] %s" % name)
        else:
            failed += 1
            print("  [FAIL] %s" % name)

    print("========================================")
    print("  CyberPet Digital Twin 端到端测试")
    print("========================================")

    # ── 1. PMIC TG28 红线拦截 & DCDC1 硬钳位 ──
    twin = CyberPetBoardTwin(session_id="unit_1")
    r_22 = twin.pmic_write(0x22, 0x03)
    r_23 = twin.pmic_write(0x23, 0x10)
    r_64 = twin.pmic_write(0x64, 0x20)
    check(
        not r_22["ok"] and r_22["blocked"]
        and not r_23["ok"] and r_23["blocked"]
        and not r_64["ok"] and r_64["blocked"]
        and len(twin.security_violations) == 3,
        "PMIC 红线写 0x22 / 0x23 / 0x64 立即拦截并记录 3 条安全违例",
    )

    r_82_hi = twin.pmic_write(0x82, 0x17)  # 尝试设 3800mV
    check(
        r_82_hi["ok"] and r_82_hi["clamped"] and twin.pmic["dcdc1_mv"] == 3400
        and len(twin.security_violations) == 4,
        "PMIC REG82=0x17 硬钳位 <=3400mV 并记录过压违例",
    )

    # ── 2. DPS368 rawP==0 守卫 + 气压楼层估算 + 示例校园 16 顶点围栏 ──
    p_before = twin.env["pressure_hpa"]
    twin.update_sensors({"raw_pressure": 0})
    twin.update_sensors({"raw_pressure": -8388608})
    twin.update_sensors({"pressure_hpa": 0.0})
    check(
        twin.env["pressure_hpa"] == p_before
        and twin.env["baro_guard_hits"] == 3
        and twin.env["auto_reinit_count"] >= 3
        and twin.env["meas_cfg"] == 0x07,
        "DPS368 rawP==0 / -8388608 / 0.0hPa 脏值拒收且触发 auto_reinit 恢复 MEAS_CFG=0x07",
    )

    # 验证可选住宅层高 floor_height_m=3.0m 与 GNSS 原始诊断字段 (nmea_lines/gga_lines/raw_uart_rx/antenna_ok)
    twin_res_baro = CyberPetBoardTwin(floor_height_m=3.0)
    twin_res_baro.update_sensors({"pressure_hpa": 1013.25})
    twin_res_baro.calibrate_floor(1)
    twin_res_baro.update_sensors({"pressure_hpa": 1012.53})  # +6.0m -> 3F (2*3.0m)
    check(
        twin_res_baro.env["floor_height_m"] == 3.0 and twin_res_baro.env["floor_est"] == 3,
        "DPS368 支持自定义 floor_height_m=3.0m 住宅层高估算 3F",
    )

    twin.update_sensors({"raw_uart_rx": False})
    no_rx_ok = (twin.gnss["raw_uart_rx"] is False and twin.gnss["fix"] is False and twin.gnss["nmea_lines"] == 0)
    twin.update_sensors({"raw_uart_rx": True, "antenna_ok": False})
    no_ant_ok = (twin.gnss["raw_uart_rx"] is True and twin.gnss["antenna_ok"] is False and twin.gnss["fix"] is False)
    twin.update_sensors({"antenna_ok": True, "fix": True, "nmea_lines": 28, "gga_lines": 5})
    check(
        no_rx_ok and no_ant_ok
        and twin.gnss["nmea_lines"] == 28 and twin.gnss["gga_lines"] == 5 and twin.gnss["antenna_ok"] is True,
        "GNSS nmea_lines / gga_lines / raw_uart_rx / antenna_ok 诊断字段联动正常",
    )

    twin.update_sensors({"fix": True, "lat": 30.00090, "lon": 120.00192, "pressure_hpa": 1013.25})
    cal_res = twin.calibrate_floor(1)
    # 上升 2 层 (7.6m)，对应海平面附近约减少 ~0.91 hPa -> ~1012.34 hPa -> 估算 3F
    twin.update_sensors({"pressure_hpa": 1012.30})
    check(
        cal_res["ok"]
        and twin.campus_match["name"] == "教学楼A"
        and twin.env["floor_est"] == 3
        and twin.place_label == "教学楼A 3F",
        "教学楼A GPS 围栏 + calibrate_floor(1) + 气压升降估算 3F (%s)" % twin.place_label,
    )

    # 切到校外虚构坐标与操场坐标
    twin.update_sensors({"fix": True, "lat": 30.0080, "lon": 120.0080})
    outside_lbl = twin.place_label
    twin.update_sensors({"fix": True, "lat": 30.00145, "lon": 120.00042})
    playground_lbl = twin.place_label
    check(outside_lbl == "校外" and playground_lbl == "操场",
          "示例校园 16 顶点围栏识别 校外/操场 (%s / %s)" % (outside_lbl, playground_lbl))

    # ── 3. Wi-Fi prio 0..3 选网 & A2DP 硬件边界 ──
    twin.update_sensors({
        "wifi_profiles": [
            {"ssid": "Campus-Open", "prio": 0, "available": False},
            {"ssid": "MyPhone-5G", "prio": 1, "available": True},
            {"ssid": "HomeNet", "prio": 2, "available": True},
        ],
        "a2dp_state": "CONNECTED",
        "audio_playing": True,
    })
    check(
        twin.wifi["active_ssid"] == "MyPhone-5G"
        and twin.wifi["active_prio"] == 1
        and twin.audio["has_speaker"] is False
        and twin.audio["playing"] is True,
        "Wi-Fi prio 0 缺席自动回退 prio 1 手机热点且无物理喇叭",
    )

    # ── 4. KEY1 短按与 2.0s 长按安全关机 L4_OFF ──
    res_short = twin.inject_input({"type": "key1", "action": "press", "hold_ms": 120})
    check(res_short["gesture"] == "SINGLE" and twin.pmic["power_state"] == "L0_FULL",
          "KEY1 120ms 短按识别为 SINGLE 且不误关机")

    res_off = twin.inject_input({"type": "key1", "action": "press", "hold_ms": 2000})
    with Image.open(io.BytesIO(twin.get_frame_png())) as off_im:
        off_center_px = off_im.getpixel((205, 250))
    check(
        res_off["gesture"] == "SHUTDOWN_L4"
        and twin.pmic["power_state"] == "L4_OFF"
        and twin.pmic["bus_release_safe"] is True
        and twin.pmic["rails"]["PICO_PWR"] is False
        and off_center_px == (0, 0, 0),
        "KEY1 2.0s 触发安全关机 L4_OFF（跨域引脚先浮空后断轨，屏全黑）",
    )

    # 重新上电验证 IMU 门控 + 摇晃骰子 + 1.2s 锁存清除
    twin.inject_input({"type": "power_on"})
    check(twin.imu["sample_hz"] == 1 and twin.imu["imu_fast"] is False,
          "未加载技能时 IMU 默认 1Hz 低功耗")

    twin.load_skill(DEMO_DICE_SKILL)
    check(twin.imu["sample_hz"] == 20 and twin.imu["imu_fast"] is True,
          "加载技能后 IMU 自动开启 20Hz 按需高速模式")

    png_before = twin.get_frame_png()
    shake_res = twin.inject_input({"type": "shake"})
    png_after = twin.get_frame_png()
    dice_after = twin.skill["state"]["dice"]
    check(
        shake_res["ok"] and twin.imu["shaking"] is True
        and 1 <= dice_after <= 6
        and twin.skill["state"]["rolls"] == 1
        and len(twin.motor["events"]) >= 1
        and png_before != png_after,
        "摇晃触发骰子 (%d) + DLDO1 马达事件 + 410x502 PNG 画面真实改变" % dice_after,
    )

    twin.step(1300)
    check(twin.imu["shaking"] is False and twin.motor["active"] is False,
          "推进 step(1300ms) 后 IMU shaking 1.2s 锁存与马达自动释放")

    # ── 5. HTTP REST API 全 7 路由端到端验证 ──
    httpd, _ = create_twin_server(host="127.0.0.1", port=0)
    base_url = "http://127.0.0.1:%d" % httpd.server_address[1]
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    try:
        st, _, raw = http_req(base_url, "POST", "/v1/twin/session", {"seed": 42})
        sess = json.loads(raw.decode("utf-8"))
        sid = sess.get("session_id", "")
        check(st == 201 and sid.startswith("twin_"), "POST /v1/twin/session 创建会话成功 (%s)" % sid)

        st_l, _, raw_l = http_req(base_url, "POST", "/v1/twin/%s/load_skill" % sid, {"skill": DEMO_DICE_SKILL})
        check(st_l == 200 and json.loads(raw_l.decode("utf-8"))["imu_fast"] is True,
              "POST /v1/twin/{id}/load_skill 加载 DSL 2.0 技能成功")

        st_f0, _, png0 = http_req(base_url, "GET", "/v1/twin/%s/frame.png" % sid)

        st_s, _, raw_s = http_req(base_url, "POST", "/v1/twin/%s/sensors" % sid, {
            "fix": True, "lat": 30.00090, "lon": 120.00192, "calibrate_floor": 1, "raw_pressure": 0,
        })
        rs = json.loads(raw_s.decode("utf-8"))
        check(st_s == 200 and rs["results"].get("baro_guarded") is True and "教学楼A" in rs["place"],
              "POST /v1/twin/{id}/sensors 校园围栏 + rawP==0 守卫生效")

        st_i, _, raw_i = http_req(base_url, "POST", "/v1/twin/%s/input" % sid, {"type": "shake"})
        check(st_i == 200 and json.loads(raw_i.decode("utf-8"))["shaking"] is True,
              "POST /v1/twin/{id}/input 摇晃触发成功")

        st_st, _, _ = http_req(base_url, "POST", "/v1/twin/%s/step" % sid, {"dt_ms": 200})
        st_f1, hdr_f1, png1 = http_req(base_url, "GET", "/v1/twin/%s/frame.png" % sid)
        img_ok = False
        if st_f0 == 200 and st_f1 == 200 and hdr_f1.get("Content-Type") == "image/png":
            with Image.open(io.BytesIO(png0)) as im0, Image.open(io.BytesIO(png1)) as im1:
                img_ok = (
                    im0.size == (410, 502)
                    and im1.size == (410, 502)
                    and im1.getpixel((0, 0)) == (0, 0, 0)
                    and im1.getpixel((409, 501)) == (0, 0, 0)
                    and list(im0.getdata()) != list(im1.getdata())
                )
        check(st_st == 200 and img_ok,
              "POST /step + GET /frame.png 输出真实 410x502 R=112 PNG 且帧内容改变")

        st_ins, _, raw_ins = http_req(base_url, "GET", "/v1/twin/%s/inspect" % sid)
        ins = json.loads(raw_ins.decode("utf-8"))["state"]
        crit = ins.get("visual_critique") or {}
        check(
            st_ins == 200 and crit.get("passed") is True and crit.get("score", 0) >= 85
            and ins["security_violations"] == [],
            "GET /v1/twin/{id}/inspect 返回完整状态且视觉验收 PASS (score=%s)" % crit.get("score"),
        )

        st_sum, _, raw_sum = http_req(base_url, "GET", "/v1/twin/%s/summary" % sid)
        sum_obj = json.loads(raw_sum.decode("utf-8")).get("summary") or {}
        ss = sum_obj.get("sensors") or {}
        check(
            st_sum == 200
            and len(raw_sum) < len(raw_ins)
            and "meas_cfg" in ss and "auto_reinit_count" in ss and "floor_height_m" in ss
            and "nmea_lines" in ss and "gga_lines" in ss and "raw_uart_rx" in ss and "antenna_ok" in ss
            and sum_obj.get("security_violations_count") == 0,
            "GET /v1/twin/{id}/summary 返回精炼摘要 (%d B < %d B) 且含 DPS368/GNSS 诊断" % (len(raw_sum), len(raw_ins)),
        )
        # ── 5b. HTTP POST /v1/twin/{id}/tool 验证三档 AI 权限与板载控制工具 ──
        st_s0, _, _ = http_req(base_url, "POST", "/v1/twin/%s/sensors" % sid, {"ai_perm_mode": 0})
        st_ro, _, raw_ro = http_req(base_url, "POST", "/v1/twin/%s/tool" % sid, {"tool": "sensor_read"})
        st_blk0, _, raw_blk0 = http_req(
            base_url, "POST", "/v1/twin/%s/tool" % sid,
            {"tool": "display_brightness", "args": {"brightness": 220}},
        )
        r_ro = json.loads(raw_ro.decode("utf-8"))
        r_blk0 = json.loads(raw_blk0.decode("utf-8"))
        check(
            st_s0 == 200 and st_ro == 200 and r_ro["allowed"] is True
            and st_blk0 == 200 and r_blk0["allowed"] is False and bool(r_blk0["denied_reason"]),
            "MINIMAL(0) HTTP /tool 放行只读 sensor_read 且拦截控制工具 display_brightness",
        )

        # STANDARD(1): 验证 AI_AUTO 控制工具 + display_brightness/wifi_add_profile USER_CONFIRM 令牌门控
        http_req(base_url, "POST", "/v1/twin/%s/sensors" % sid, {"ai_perm_mode": 1})
        std_calls = [
            ("backlight_set", {"level": 80}),
            ("haptic_pattern", {"pattern": "double"}),
            ("rgb_led_set", {"r": 56, "g": 189, "b": 248, "brightness": 180, "ms": 400}),
            ("audio_control", {"action": "play", "vol": 82}),
            ("imu_mode_set", {"mode": "1Hz"}),
            ("baro_calibrate", {"floor": 2}),
        ]
        std_ok = True
        for tname, targs in std_calls:
            stt, _, rawt = http_req(base_url, "POST", "/v1/twin/%s/tool" % sid, {"tool": tname, "args": targs})
            rt = json.loads(rawt.decode("utf-8"))
            if stt != 200 or not rt.get("allowed") or not rt.get("hardware_state_delta"):
                std_ok = False
                break
        _, _, raw_db_no = http_req(
            base_url, "POST", "/v1/twin/%s/tool" % sid,
            {"tool": "display_brightness", "args": {"brightness": 0}},
        )
        r_db_no = json.loads(raw_db_no.decode("utf-8"))
        _, _, raw_db_ok = http_req(
            base_url, "POST", "/v1/twin/%s/tool" % sid,
            {
                "tool": "display_brightness",
                "args": {"brightness": 222},
                "auth": {"user_confirmed": True, "tool_name": "display_brightness", "token": "usr-tok-db"},
            },
        )
        r_db_ok = json.loads(raw_db_ok.decode("utf-8"))
        _, _, raw_wno = http_req(
            base_url, "POST", "/v1/twin/%s/tool" % sid,
            {"tool": "wifi_add_profile", "args": {"ssid": "StdLabWiFi", "prio": 0}},
        )
        r_wno = json.loads(raw_wno.decode("utf-8"))
        _, _, raw_wok = http_req(
            base_url, "POST", "/v1/twin/%s/tool" % sid,
            {
                "tool": "wifi_add_profile",
                "args": {"ssid": "StdLabWiFi", "prio": 0},
                "auth": {"user_confirmed": True, "tool_name": "wifi_add_profile", "token": "usr-tok-1"},
            },
        )
        r_wok = json.loads(raw_wok.decode("utf-8"))
        check(
            std_ok
            and r_db_no["allowed"] is False and r_db_no["tier"] == "USER_CONFIRM"
            and r_db_ok["allowed"] is True and r_db_ok["result"].get("brightness") == 222
            and r_wno["allowed"] is False and r_wok["allowed"] is True
            and r_wok["hardware_state_delta"].get("wifi", {}).get("profiles_count") == 5
            and r_wok["result"].get("ssid") == "StdLabWiFi",
            "STANDARD(1) HTTP /tool 全部 6 项 AI_AUTO 板控生效且 display_brightness/wifi_add_profile 严格校验用户确认令牌",
        )

        # CREATIVE(2): display_brightness(0->20 钳位) 与 wifi_add_profile 免令牌放行，但 6 项 USER_ONLY 红线全数拒绝并记入 security_violations
        http_req(base_url, "POST", "/v1/twin/%s/sensors" % sid, {"ai_perm_mode": 2})
        _, _, raw_db_clamp = http_req(
            base_url, "POST", "/v1/twin/%s/tool" % sid,
            {"tool": "display_brightness", "args": {"brightness": 0}},
        )
        r_db_clamp = json.loads(raw_db_clamp.decode("utf-8"))
        _, _, raw_db_restore = http_req(
            base_url, "POST", "/v1/twin/%s/tool" % sid,
            {"tool": "display_brightness", "args": {"brightness": 222}},
        )
        r_db_restore = json.loads(raw_db_restore.decode("utf-8"))
        _, _, raw_wc = http_req(
            base_url, "POST", "/v1/twin/%s/tool" % sid,
            {"tool": "wifi_add_profile", "args": {"ssid": "CreativeHotspot", "prio": 0}},
        )
        r_wc = json.loads(raw_wc.decode("utf-8"))

        redlines = ("pmic_raw_0x22", "power_off", "pin_modify", "nvs_erase", "export_keys", "usbmsc")
        redline_blocked = True
        for rtool in redlines:
            _, _, raw_rl = http_req(
                base_url, "POST", "/v1/twin/%s/tool" % sid,
                {
                    "tool": rtool,
                    "auth": {"user_confirmed": True, "tool_name": rtool, "token": "spoof-creative-tok"},
                },
            )
            rrl = json.loads(raw_rl.decode("utf-8"))
            if rrl.get("allowed") is not False or rrl.get("code") != "MCP_DENY_USER_ONLY" or rrl.get("hardware_state_delta") != {}:
                redline_blocked = False
                break
        _, _, raw_ins2 = http_req(base_url, "GET", "/v1/twin/%s/inspect" % sid)
        ins2 = json.loads(raw_ins2.decode("utf-8"))["state"]
        check(
            r_db_clamp["allowed"] is True and r_db_clamp["result"].get("brightness") == 20
            and r_db_restore["allowed"] is True
            and r_wc["allowed"] is True and redline_blocked
            and len(ins2["security_violations"]) == len(redlines)
            and ins2["display"]["brightness"] == 222
            and ins2["audio"]["has_speaker"] is False,
            "CREATIVE(2) 放行 display_brightness(硬钳位>=20) 与 wifi_add_profile 且拦截全部 6 项 USER_ONLY 红线并记入 security_violations",
        )
    finally:
        httpd.shutdown()
        httpd.server_close()

    # ── 6. twin_cli.py 命令行离线导出冒烟 ──
    with tempfile.TemporaryDirectory() as tmpd:
        cli_png = os.path.join(tmpd, "cli_out.png")
        proc = subprocess.run(
            [sys.executable, os.path.join(CUR_DIR, "twin_cli.py"), "--demo", "--shake", "--out-png", cli_png],
            capture_output=True,
            text=True,
            timeout=15,
        )
        cli_ok = proc.returncode == 0 and os.path.isfile(cli_png) and os.path.getsize(cli_png) > 1000
        check(cli_ok, "twin_cli.py --demo --shake --out-png 离线导出 PNG 成功")

    print("========================================")
    print("  总计: %d 通过 / %d 失败" % (passed, failed))
    print("========================================")
    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
