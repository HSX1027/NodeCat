#!/usr/bin/env python3
"""
CyberPet 全板数字孪生命令行入口 (twin_cli.py)。

支持：
  1. 加载 DSL 2.0 技能文件、注入传感/触摸/摇晃/KEY1 刺激并导出 410x502 R=112 截图与验收报告；
  2. 一键运行演示模式 (--demo) 或启动 HTTP REST API (--serve)。
"""

import argparse
import json
import os
import sys

CUR_DIR = os.path.dirname(os.path.abspath(__file__))
if CUR_DIR not in sys.path:
    sys.path.insert(0, CUR_DIR)

from board_twin import CyberPetBoardTwin  # noqa: E402
from twin_api import create_twin_server  # noqa: E402


DEMO_DICE_SKILL = {
    "format": "cpet-dsl",
    "version": 2,
    "name": "shake_dice_demo",
    "state": {"dice": 1, "rolls": 0, "hint": "摇一摇或点击掷骰子"},
    "events": {
        "on_shake": [
            {"op": "rand", "var": "dice", "min": 1, "max": 6},
            {"op": "inc", "var": "rolls", "by": 1},
            {"op": "vibrate", "ms": 120, "level": 2},
            {"op": "led", "rgb": "#38BDF8", "ms": 400},
            {"op": "set", "var": "hint", "val": "手气已锁定"},
        ],
        "on_tap": [
            {"op": "rand", "var": "dice", "min": 1, "max": 6},
            {"op": "inc", "var": "rolls", "by": 1},
            {"op": "vibrate", "ms": 80, "level": 1},
        ],
    },
    "elements": [
        {"id": "card_bg", "type": "card", "x": 24, "y": 54, "w": 362, "h": 346},
        {"id": "title_lbl", "type": "hero", "x": 58, "y": 66, "w": 294, "h": 36, "text": "摇晃幸运骰子", "tier": "title", "color": "#38BDF8"},
        {"id": "dice_val", "type": "hero", "x": 115, "y": 124, "w": 180, "h": 64, "text": "{dice}", "tier": "num_lg", "color": "#F8FAFC"},
        {"id": "rolls_bar", "type": "bar", "x": 54, "y": 212, "w": 302, "h": 18, "val_var": "rolls", "color": "#34D399"},
        {"id": "hint_lbl", "type": "text", "x": 44, "y": 252, "w": 322, "h": 40, "text": "{hint}", "tier": "body", "color": "#94A3B8"},
        {"id": "btn_roll", "type": "button", "x": 85, "y": 324, "w": 240, "h": 48, "label": "点击再掷一次", "bg": "#38BDF8", "fg": "#052028"},
    ],
}


def main():
    ap = argparse.ArgumentParser(description="CyberPet Digital Twin CLI")
    ap.add_argument("--serve", action="store_true", help="启动 HTTP REST API 服务")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--skill", help="DSL 2.0 技能 JSON 路径")
    ap.add_argument("--demo", action="store_true", help="运行内置摇晃骰子演示")
    ap.add_argument("--shake", action="store_true", help="注入 IMU 摇晃刺激")
    ap.add_argument("--tap", action="store_true", help="注入 CST820 点击刺激")
    ap.add_argument("--step-ms", type=int, default=200, help="推进仿真毫秒数")
    ap.add_argument("--lat", type=float, help="设置 GNSS 纬度")
    ap.add_argument("--lon", type=float, help="设置 GNSS 经度")
    ap.add_argument("--pressure", type=float, help="设置 DPS368 气压 (hPa)")
    ap.add_argument("--out-png", help="导出 410x502 PNG 路径")
    args = ap.parse_args()

    if args.serve:
        httpd, _ = create_twin_server(host=args.host, port=args.port)
        print("[TWIN-CLI] HTTP API listening on http://%s:%d" % (args.host, httpd.server_address[1]))
        try:
            httpd.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            httpd.server_close()
        return

    twin = CyberPetBoardTwin(session_id="cli")
    if args.skill:
        with open(args.skill, "r", encoding="utf-8") as f:
            twin.load_skill(json.load(f))
    elif args.demo:
        twin.load_skill(DEMO_DICE_SKILL)

    sens = {}
    if args.lat is not None and args.lon is not None:
        sens["lat"] = args.lat
        sens["lon"] = args.lon
    if args.pressure is not None:
        sens["pressure_hpa"] = args.pressure
    if sens:
        twin.update_sensors(sens)

    if args.shake:
        twin.inject_input({"type": "shake"})
    if args.tap:
        twin.inject_input({"type": "tap", "x": 205, "y": 348})
    if args.step_ms > 0:
        twin.step(args.step_ms)

    if args.out_png:
        os.makedirs(os.path.dirname(os.path.abspath(args.out_png)), exist_ok=True)
        with open(args.out_png, "wb") as f:
            f.write(twin.get_frame_png())

    print(json.dumps(twin.inspect(), ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
