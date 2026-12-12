#!/usr/bin/env python3
"""
CyberPet 数字孪生轻量 HTTP REST API（零外部依赖，Python 标准库 http.server）。

路由清单：
  - POST /v1/twin/session          创建新数字孪生会话 (返回 session_id)
  - POST /v1/twin/{id}/sensors     注入传感器 / PMIC / GPS / Wi-Fi / A2DP / ai_perm_mode 状态
  - POST /v1/twin/{id}/input       注入交互事件 (tap / swipe / shake / key1 / power_on)
  - POST /v1/twin/{id}/load_skill  加载 DSL 2.0 微技能 JSON
  - POST /v1/twin/{id}/tool        以 AI/USER_LOCAL 身份调用板子控制工具并返回 allowed / denied_reason / hardware_state_delta
  - POST /v1/twin/{id}/step        推进时钟 dt_ms
  - GET  /v1/twin/{id}/frame.png   导出 410x502 R=112 真机等效 PNG 画面
  - GET  /v1/twin/{id}/summary     获取精炼摘要 JSON（屏幕/传感/外设事件/权限档位/违例数）
  - GET  /v1/twin/{id}/inspect     获取完整硬件态、安全违例与视觉自检 JSON
"""

import argparse
import json
import os
import secrets
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse

CUR_DIR = os.path.dirname(os.path.abspath(__file__))
if CUR_DIR not in sys.path:
    sys.path.insert(0, CUR_DIR)

from board_twin import CyberPetBoardTwin  # noqa: E402


class TwinSessionStore:
    """线程安全的数字孪生会话管理器。"""

    def __init__(self, max_sessions=32):
        self._lock = threading.Lock()
        self._sessions = {}
        self._max_sessions = int(max_sessions)

    def create(self, seed=None, ai_perm_mode=1):
        with self._lock:
            if len(self._sessions) >= self._max_sessions:
                oldest_id = next(iter(self._sessions))
                del self._sessions[oldest_id]
            sid = "twin_" + secrets.token_hex(6)
            twin = CyberPetBoardTwin(
                session_id=sid,
                seed=seed if seed is not None else 20261212,
                ai_perm_mode=1 if ai_perm_mode is None else ai_perm_mode,
            )
            self._sessions[sid] = twin
            return twin

    def get(self, sid):
        with self._lock:
            return self._sessions.get(sid)


def _read_json_body(handler, max_bytes=262144):
    try:
        length = int(handler.headers.get("Content-Length", "0") or "0")
    except ValueError:
        return None, "invalid_content_length"
    if length < 0 or length > max_bytes:
        return None, "payload_too_large"
    if length == 0:
        return {}, None
    raw = handler.rfile.read(length)
    try:
        obj = json.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError):
        return None, "invalid_json"
    if not isinstance(obj, dict):
        return None, "json_object_required"
    return obj, None


def _send_json(handler, status, payload):
    body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
    handler.send_response(status)
    handler.send_header("Content-Type", "application/json; charset=utf-8")
    handler.send_header("Content-Length", str(len(body)))
    handler.end_headers()
    handler.wfile.write(body)


def _send_png(handler, png_bytes):
    handler.send_response(200)
    handler.send_header("Content-Type", "image/png")
    handler.send_header("Content-Length", str(len(png_bytes)))
    handler.end_headers()
    handler.wfile.write(png_bytes)


def _make_handler(store):
    class TwinRequestHandler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _parse_twin_route(self):
            path = urlparse(self.path).path.rstrip("/") or "/"
            parts = [p for p in path.split("/") if p]
            if len(parts) == 3 and parts[0] == "v1" and parts[1] == "twin" and parts[2] == "session":
                return "session", None, None
            if len(parts) == 4 and parts[0] == "v1" and parts[1] == "twin":
                return "item", parts[2], parts[3]
            return "unknown", None, None

        def do_GET(self):
            kind, sid, action = self._parse_twin_route()
            if kind != "item":
                _send_json(self, 404, {"ok": False, "error": "not_found"})
                return
            twin = store.get(sid)
            if twin is None:
                _send_json(self, 404, {"ok": False, "error": "session_not_found"})
                return
            if action == "frame.png":
                _send_png(self, twin.get_frame_png())
                return
            if action == "summary":
                _send_json(self, 200, {"ok": True, "summary": twin.summary()})
                return
            if action == "inspect":
                _send_json(self, 200, {"ok": True, "state": twin.inspect()})
                return
            _send_json(self, 404, {"ok": False, "error": "not_found"})

        def do_POST(self):
            kind, sid, action = self._parse_twin_route()
            body, err = _read_json_body(self)
            if err is not None:
                _send_json(self, 400, {"ok": False, "error": err})
                return

            if kind == "session":
                twin = store.create(seed=body.get("seed"), ai_perm_mode=body.get("ai_perm_mode", 1))
                _send_json(self, 201, {"ok": True, "session_id": twin.session_id, "state": twin.inspect()})
                return

            if kind != "item":
                _send_json(self, 404, {"ok": False, "error": "not_found"})
                return

            twin = store.get(sid)
            if twin is None:
                _send_json(self, 404, {"ok": False, "error": "session_not_found"})
                return

            if action == "sensors":
                res = twin.update_sensors(body)
                _send_json(self, 200 if res.get("ok") else 400, res)
                return
            if action == "input":
                res = twin.inject_input(body)
                _send_json(self, 200 if res.get("ok") else 400, res)
                return
            if action == "load_skill":
                skill_obj = body.get("skill") if "skill" in body else body
                res = twin.load_skill(skill_obj)
                _send_json(self, 200 if res.get("ok") else 400, res)
                return
            if action == "tool":
                tool_name = body.get("tool") or body.get("name") or ""
                if not isinstance(tool_name, str) or not tool_name.strip():
                    _send_json(self, 400, {"ok": False, "error": "missing_tool_name"})
                    return
                args = body.get("args") or body.get("arguments") or body.get("params")
                if args is None:
                    args = {
                        k: v for k, v in body.items()
                        if k not in ("tool", "name", "caller", "auth")
                    }
                res = twin.call_tool(
                    tool_name.strip(),
                    args=args,
                    caller=body.get("caller", "AI"),
                    auth=body.get("auth"),
                )
                _send_json(self, 200, res)
                return
            if action == "step":
                dt_ms = int(body.get("dt_ms", 100))
                snap = twin.step(dt_ms)
                _send_json(self, 200, {"ok": True, "state": snap})
                return

            _send_json(self, 404, {"ok": False, "error": "not_found"})

    return TwinRequestHandler


def create_twin_server(host="127.0.0.1", port=8765, max_sessions=32):
    store = TwinSessionStore(max_sessions=max_sessions)
    httpd = ThreadingHTTPServer((host, int(port)), _make_handler(store))
    return httpd, store


def main():
    ap = argparse.ArgumentParser(description="CyberPet Digital Twin HTTP API Server")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8765)
    args = ap.parse_args()

    httpd, _ = create_twin_server(host=args.host, port=args.port)
    print("[TWIN-API] Listening on http://%s:%d" % (args.host, httpd.server_address[1]))
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        httpd.server_close()


if __name__ == "__main__":
    main()
