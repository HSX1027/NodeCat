#!/usr/bin/env python3
"""
CyberPet Mobile Portal 服务端端到端自动化测试（仅 Python 3 标准库）。
"""

import json
import os
import sys
import tempfile
import threading
import urllib.error
import urllib.request

THIS_DIR = os.path.dirname(os.path.abspath(__file__))
if THIS_DIR not in sys.path:
    sys.path.insert(0, THIS_DIR)

from server import create_server


class FakeClock:
    def __init__(self, initial=1760000000):
        self.now = int(initial)

    def __call__(self):
        return self.now

    def advance(self, seconds):
        self.now += int(seconds)


def http_req(base_url, method, path, body=None, headers=None):
    hdrs = dict(headers or {})
    data = None
    if body is not None:
        data = json.dumps(body, ensure_ascii=False).encode("utf-8")
        hdrs.setdefault("Content-Type", "application/json; charset=utf-8")
    req = urllib.request.Request(base_url + path, data=data, headers=hdrs, method=method)
    try:
        with urllib.request.urlopen(req, timeout=5) as resp:
            raw = resp.read()
            ctype = resp.headers.get("Content-Type", "")
            return resp.status, ctype, raw
    except urllib.error.HTTPError as exc:
        raw = exc.read()
        ctype = exc.headers.get("Content-Type", "") if exc.headers else ""
        return exc.code, ctype, raw


def http_json(base_url, method, path, body=None, headers=None):
    st, _, raw = http_req(base_url, method, path, body=body, headers=headers)
    return st, json.loads(raw.decode("utf-8"))


def run_tests():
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

    clock = FakeClock()

    with tempfile.TemporaryDirectory() as tmpdir:
        friends_path = os.path.join(tmpdir, "friends.json")
        portal_db = os.path.join(tmpdir, "portal.db")

        httpd, _ = create_server(
            host="127.0.0.1",
            port=0,
            friends_path=friends_path,
            clock_fn=clock,
            portal_db_path=portal_db,
        )
        port = httpd.server_address[1]
        base_url = "http://127.0.0.1:%d" % port
        th = threading.Thread(target=httpd.serve_forever, daemon=True)
        th.start()

        try:
            print("========================================")
            print("  CyberPet Mobile Portal 端到端测试")
            print("========================================")

            # 1. 静态 PWA 资源 + 既有接口兼容性检查
            st, ct, raw = http_req(base_url, "GET", "/")
            html = raw.decode("utf-8")
            check(st == 200 and "text/html" in ct and "CyberPet" in html and "撸猫" in html
                  and "openWifiBtn" in html and "wifiModal" in html and "/wifi_add" in html,
                  "GET / 返回 Mobile Portal PWA 页面且含本体引导与配网模态框")

            st, ct, raw = http_req(base_url, "GET", "/manifest.json")
            manifest = json.loads(raw.decode("utf-8"))
            check(st == 200 and "manifest" in ct and manifest.get("name") == "CyberPet Portal",
                  "GET /manifest.json 返回有效 PWA 清单")

            st, ct, raw = http_req(base_url, "GET", "/icon.svg")
            check(st == 200 and "svg" in ct and b"<svg" in raw,
                  "GET /icon.svg 返回有效矢量图标")

            st, health = http_json(base_url, "GET", "/health")
            check(st == 200 and health.get("ok") is True,
                  "既有 /health 接口保持可用")

            st, loc_sync = http_json(base_url, "POST", "/v1/loc/sync", {
                "device_id": "CP-LOC001",
                "device_token": "tok_loc_12345678",
                "pet_name": "小橘",
                "pubkey": "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=",
                "mode": "e2ee",
            })
            check(st == 200 and loc_sync.get("ok") is True,
                  "既有 /v1/loc/sync 寻伴接口完全兼容")

            # 2. 板子上报 IDLE 快照并生成配对码
            dev_id = "CP-PORTAL01"
            dev_tok = "board_secret_token_9988"
            st, b_sync0 = http_json(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
                "pet_name": "糯米",
                "presence": "IDLE",
                "place_label": "示例校园·教学楼A",
                "mood": "开心",
                "batt": 88,
                "presence_ttl_sec": 90,
            })
            pair_code = b_sync0.get("pair_code", "")
            check(st == 200 and b_sync0.get("ok") is True and len(pair_code) == 6 and pair_code.isalnum(),
                  "板子首次 /v1/portal/board/sync 注册成功并返回 6 位配对码")

            # 板子 token 错误校验
            st, b_bad = http_json(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": "wrong_token",
                "presence": "IDLE",
            })
            check(st == 401 and b_bad.get("error") == "invalid_token",
                  "板子错误 device_token 被拒绝 (401)")

            # 3. 手机端配对鉴权（容错空格/大小写、错误码、未授权访问）
            st, unauth = http_json(base_url, "GET", "/v1/portal/mobile/state")
            check(st == 401 and unauth.get("error") == "unauthorized",
                  "未携带 portal_token 访问 /mobile/state 被拒绝 (401)")

            st, bad_tok = http_json(
                base_url, "GET", "/v1/portal/mobile/state",
                headers={"Authorization": "Bearer forged_invalid_token_123456"}
            )
            check(st == 401 and bad_tok.get("error") == "unauthorized",
                  "伪造 portal_token 访问 /mobile/state 被拒绝 (401)")

            st, wrong_pair = http_json(base_url, "POST", "/v1/portal/mobile/pair", {
                "device_id": dev_id,
                "pair_code": "000000" if pair_code != "000000" else "999999",
            })
            check(st == 403 and wrong_pair.get("error") == "pair_code_mismatch",
                  "错误配对码返回 403 pair_code_mismatch")

            formatted_code = (" " + pair_code[:3] + "-" + pair_code[3:]).lower()
            st, pair_ok = http_json(base_url, "POST", "/v1/portal/mobile/pair", {
                "device_id": dev_id.lower(),
                "pair_code": formatted_code,
            })
            portal_token = pair_ok.get("portal_token", "")
            check(st == 200 and pair_ok.get("ok") is True and len(portal_token) >= 16
                  and pair_ok.get("device_id") == dev_id,
                  "手机容错大小写/连字符配对成功并签发 portal_token")

            auth_hdr = {"Authorization": "Bearer " + portal_token}

            # 4. 手机查状态 + 发消息 -> 板子拉取 + ack + 猫回复 -> 手机增量轮询
            clock.advance(5)
            st, m_state = http_json(base_url, "GET", "/v1/portal/mobile/state", headers=auth_hdr)
            check(st == 200 and m_state.get("presence") == "IDLE"
                  and m_state.get("place_label") == "示例校园·教学楼A"
                  and m_state.get("batt") == 88
                  and m_state.get("last_seen_ago_sec") == 5,
                  "手机 /mobile/state 返回完整身体快照与延迟秒数")

            st, m_send1 = http_json(base_url, "POST", "/v1/portal/mobile/send", {
                "content": "小猫今天在教室乖不乖呀？",
            }, headers=auth_hdr)
            msg1_id = m_send1.get("user_message", {}).get("id", 0)
            check(st == 200 and msg1_id > 0 and m_send1.get("auto_reply") is None
                  and m_send1.get("user_message", {}).get("acked_by_board") == 0,
                  "IDLE 状态下手机发消息入队，不触发自动回复")

            # 板子拉取并确认 + 回复
            st, b_pull1 = http_json(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
                "presence": "IDLE",
            })
            pend1 = b_pull1.get("pending_messages", [])
            check(st == 200 and len(pend1) == 1 and pend1[0]["id"] == msg1_id
                  and pend1[0]["content"] == "小猫今天在教室乖不乖呀？",
                  "板子 /board/sync 拉取到用户留言")

            # 不传 ack_msg_id 再拉一次，确认不会“读即焚”丢失
            st, b_pull_dup = http_json(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
            })
            check(st == 200 and len(b_pull_dup.get("pending_messages", [])) == 1,
                  "未提交 ack_msg_id 前消息保留（防读即焚丢消息）")

            # 提交 ack_msg_id + 猫回复
            st, b_ack = http_json(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
                "ack_msg_id": msg1_id,
                "replies": [{"content": "喵~ 本猫正在前排认真听讲，一点没打盹！"}],
            })
            check(st == 200 and b_ack.get("pending_messages") == [] and b_ack.get("has_more") is False,
                  "提交 ack_msg_id 后待拉列表清空并提交猫回复")

            st, m_msgs_all = http_json(base_url, "GET", "/v1/portal/mobile/messages?after_id=0", headers=auth_hdr)
            msgs_list = m_msgs_all.get("messages", [])
            check(st == 200 and len(msgs_list) == 2
                  and msgs_list[0]["acked_by_board"] == 1
                  and msgs_list[1]["sender"] == "cat"
                  and "认真听讲" in msgs_list[1]["content"],
                  "手机增量拉取看到已送达状态与猫回复 (sender=cat)")

            last_seen_id = m_msgs_all.get("last_id", 0)
            st, m_msgs_inc = http_json(
                base_url, "GET", "/v1/portal/mobile/messages?after_id=%d" % last_seen_id, headers=auth_hdr
            )
            check(st == 200 and m_msgs_inc.get("messages") == [] and m_msgs_inc.get("last_id") == last_seen_id,
                  "游标 after_id 增量拉取无新消息时返回空数组")

            # 5. < 1500 B 分页预算与超长单条截断测试
            sent_long_ids = []
            for idx in range(6):
                txt = ("第%d条长消息：" % (idx + 1)) + ("喵呜测试内容ABC123，" * 22)
                st, r_long = http_json(base_url, "POST", "/v1/portal/mobile/send", {"content": txt}, headers=auth_hdr)
                if st == 200:
                    sent_long_ids.append(r_long["user_message"]["id"])
            check(len(sent_long_ids) == 6, "连续发送 6 条长消息成功入队")

            delivered_ids = []
            max_payload_bytes = 0
            saw_has_more = False
            for _ in range(10):
                st, ct, raw_b = http_req(base_url, "POST", "/v1/portal/board/sync", {
                    "device_id": dev_id,
                    "device_token": dev_tok,
                    "ack_msg_id": delivered_ids[-1] if delivered_ids else 0,
                })
                max_payload_bytes = max(max_payload_bytes, len(raw_b))
                obj = json.loads(raw_b.decode("utf-8"))
                if obj.get("has_more"):
                    saw_has_more = True
                batch = obj.get("pending_messages", [])
                for item in batch:
                    delivered_ids.append(item["id"])
                if not obj.get("has_more"):
                    # 确认最后一批
                    if batch:
                        http_json(base_url, "POST", "/v1/portal/board/sync", {
                            "device_id": dev_id,
                            "device_token": dev_tok,
                            "ack_msg_id": batch[-1]["id"],
                        })
                    break
            check(delivered_ids == sent_long_ids and saw_has_more and max_payload_bytes < 1500,
                  "< 1500 B 分页下发完整无遗漏（最大响应 %d B, has_more 生效）" % max_payload_bytes)

            # 单条接近 MAX_USER_MSG_CHARS 的纯中文超长消息也不得突破 1500 B
            huge_zh = "猫猫大长篇" * 195  # 975 chars -> ~2925 UTF-8 bytes
            st, r_huge = http_json(base_url, "POST", "/v1/portal/mobile/send", {"content": huge_zh}, headers=auth_hdr)
            huge_id = r_huge["user_message"]["id"]
            st, _, raw_huge = http_req(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
            })
            huge_resp = json.loads(raw_huge.decode("utf-8"))
            pend_h = huge_resp.get("pending_messages", [])
            check(len(raw_huge) < 1500 and len(pend_h) == 1 and pend_h[0].get("truncated") is True,
                  "单条超大 UTF-8 消息安全截断，板子响应体仅 %d B (< 1500 B)" % len(raw_huge))
            # ack 掉这条超长消息
            http_json(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
                "ack_msg_id": huge_id,
            })

            # 6. DJ_BUSY 场景：自动回复 + 暂停向板子下发 + 切回 IDLE 后补拉
            clock.advance(10)
            st, b_dj = http_json(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
                "presence": "DJ_BUSY",
                "track_title": "我记得 - 赵雷",
                "mood": "陶醉",
                "batt": 86,
            })
            check(st == 200 and b_dj.get("presence") == "DJ_BUSY",
                  "板子切换至 DJ_BUSY 并上报当前曲目")

            st, m_dj_state = http_json(base_url, "GET", "/v1/portal/mobile/state", headers=auth_hdr)
            check(st == 200 and m_dj_state.get("presence") == "DJ_BUSY"
                  and m_dj_state.get("track_title") == "我记得 - 赵雷",
                  "手机 /mobile/state 实时反映 DJ_BUSY 与曲目名")

            st, m_dj_send = http_json(base_url, "POST", "/v1/portal/mobile/send", {
                "content": "这首歌我也超喜欢，放完记得喝水！",
            }, headers=auth_hdr)
            auto_rep = m_dj_send.get("auto_reply") or {}
            dj_msg_id = m_dj_send.get("user_message", {}).get("id", 0)
            check(st == 200 and m_dj_send.get("presence") == "DJ_BUSY"
                  and auto_rep.get("sender") == "auto"
                  and auto_rep.get("content", "").startswith("【自动回复】正在打碟，勿扰")
                  and "我记得 - 赵雷" in auto_rep.get("content", ""),
                  "DJ_BUSY 期间手机发消息秒回“正在打碟，勿扰”并带曲目名")

            # DJ_BUSY 期间板子若心跳，不应下发用户留言正文
            clock.advance(15)
            st, b_dj_hold = http_json(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
                "presence": "DJ_BUSY",
                "track_title": "我记得 - 赵雷",
            })
            check(st == 200 and b_dj_hold.get("pending_messages") == [] and b_dj_hold.get("has_more") is True,
                  "DJ_BUSY 期间板子暂停下发用户留言，仅提示 has_more=True")

            # 播完切回 IDLE，立即收到打碟期间的留言
            clock.advance(20)
            st, b_back_idle = http_json(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
                "presence": "IDLE",
                "track_title": "",
            })
            pend_idle = b_back_idle.get("pending_messages", [])
            check(st == 200 and b_back_idle.get("presence") == "IDLE"
                  and len(pend_idle) == 1 and pend_idle[0]["id"] == dj_msg_id
                  and "喝水" in pend_idle[0]["content"],
                  "播完切回 IDLE 后立即补拉到 DJ_BUSY 期间积压的用户留言")
            http_json(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
                "ack_msg_id": dj_msg_id,
            })

            # 6.5 远程 Wi-Fi 配网指令：手机侧严禁明文回显密码，板子侧下发完整指令（prio 越小越优先：0/1/2/3）
            wifi_secret = "SecretPass!99"
            wifi_cmd = '/wifi_add ssid="Campus Dorm 5G" pass="%s" prio=0' % wifi_secret
            st, w_send = http_json(base_url, "POST", "/v1/portal/mobile/send", {
                "content": wifi_cmd,
            }, headers=auth_hdr)
            w_umsg = w_send.get("user_message", {})
            wifi_msg_id = w_umsg.get("id", 0)
            check(st == 200 and wifi_msg_id > 0
                  and wifi_secret not in json.dumps(w_send, ensure_ascii=False)
                  and "pass=******" in w_umsg.get("content", "")
                  and w_umsg.get("display_content") == "📶 发送 Wi-Fi 配置：Campus Dorm 5G（学校网，密码已隐藏）",
                  "配网 /mobile/send 返回体隐藏密码并生成友好 display_content (prio=0 学校网)")

            wifi_open_cmd = "/wifi_add ssid=Campus-Open pass= prio=1"
            st, w_open = http_json(base_url, "POST", "/v1/portal/mobile/send", {
                "content": wifi_open_cmd,
            }, headers=auth_hdr)
            check(st == 200
                  and w_open.get("user_message", {}).get("display_content") == "📶 发送 Wi-Fi 配置：Campus-Open（手机热点，开放网络）",
                  "开放网络配网展示“手机热点，开放网络”友好文案 (prio=1)")

            wifi_home_cmd = '/wifi_add ssid=HomeWiFi pass=home8888 prio=2'
            st, w_home = http_json(base_url, "POST", "/v1/portal/mobile/send", {
                "content": wifi_home_cmd,
            }, headers=auth_hdr)
            check(st == 200
                  and "home8888" not in json.dumps(w_home, ensure_ascii=False)
                  and w_home.get("user_message", {}).get("display_content") == "📶 发送 Wi-Fi 配置：HomeWiFi（家中 Wi-Fi，密码已隐藏）",
                  "家中 Wi-Fi 脱敏文案对齐 (prio=2)")

            wifi_custom_cmd = '/wifi_add ssid=LabGuest pass=lab12345 prio=3'
            st, w_custom = http_json(base_url, "POST", "/v1/portal/mobile/send", {
                "content": wifi_custom_cmd,
            }, headers=auth_hdr)
            w_last_id = w_custom.get("user_message", {}).get("id", 0)
            check(st == 200
                  and "lab12345" not in json.dumps(w_custom, ensure_ascii=False)
                  and w_custom.get("user_message", {}).get("display_content") == "📶 发送 Wi-Fi 配置：LabGuest（自定义，密码已隐藏）",
                  "自定义网络脱敏文案对齐 (prio=3)")

            st, w_hist = http_json(
                base_url,
                "GET",
                "/v1/portal/mobile/messages?after_id=%d" % (wifi_msg_id - 1),
                headers=auth_hdr,
            )
            w_hist_raw = json.dumps(w_hist, ensure_ascii=False)
            w_msgs = w_hist.get("messages", [])
            check(st == 200 and len(w_msgs) == 4
                  and wifi_secret not in w_hist_raw
                  and "home8888" not in w_hist_raw
                  and "lab12345" not in w_hist_raw
                  and w_msgs[0].get("display_content") == "📶 发送 Wi-Fi 配置：Campus Dorm 5G（学校网，密码已隐藏）"
                  and "pass=******" in w_msgs[0].get("content", ""),
                  "手机 /mobile/messages 历史拉取对 wifi_add 密码完全脱敏")

            st, b_wifi = http_json(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
                "presence": "IDLE",
            })
            b_pend = b_wifi.get("pending_messages", [])
            check(st == 200 and len(b_pend) == 4
                  and b_pend[0]["content"] == wifi_cmd
                  and b_pend[1]["content"] == wifi_open_cmd
                  and b_pend[2]["content"] == wifi_home_cmd
                  and b_pend[3]["content"] == wifi_custom_cmd,
                  "板子 /board/sync 收到未脱敏完整 /wifi_add 配网指令")
            http_json(base_url, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
                "ack_msg_id": w_last_id,
            })

            # 7. TTL 过期自动降级为 OFFLINE + 离线自动回复 + 上线补拉
            clock.advance(95)  # > presence_ttl_sec (90s)
            st, m_off_state = http_json(base_url, "GET", "/v1/portal/mobile/state", headers=auth_hdr)
            check(st == 200 and m_off_state.get("presence") == "OFFLINE"
                  and m_off_state.get("raw_presence") == "IDLE"
                  and m_off_state.get("last_seen_ago_sec") == 95,
                  "超过 presence_ttl_sec=90s 自动判定为 OFFLINE")

            st, m_off_send = http_json(base_url, "POST", "/v1/portal/mobile/send", {
                "content": "睡觉了么？醒了回我一声~",
            }, headers=auth_hdr)
            off_auto = m_off_send.get("auto_reply") or {}
            off_msg_id = m_off_send.get("user_message", {}).get("id", 0)
            check(st == 200 and m_off_send.get("presence") == "OFFLINE"
                  and off_auto.get("sender") == "auto"
                  and "本体离线" in off_auto.get("content", ""),
                  "OFFLINE 期间手机发消息秒回本体离线自动回复并排队")

            # 重启服务端进程（复用同一 portal.db）验证 SQLite 持久化不丢 token 与未送达留言
            httpd.shutdown()
            httpd.server_close()

            httpd2, _ = create_server(
                host="127.0.0.1",
                port=0,
                friends_path=friends_path,
                clock_fn=clock,
                portal_db_path=portal_db,
            )
            httpd = httpd2
            base_url2 = "http://127.0.0.1:%d" % httpd.server_address[1]
            threading.Thread(target=httpd.serve_forever, daemon=True).start()

            st, m_persist = http_json(base_url2, "GET", "/v1/portal/mobile/messages?after_id=0", headers=auth_hdr)
            check(st == 200 and any(m["id"] == off_msg_id for m in m_persist.get("messages", [])),
                  "服务端重启后 portal.db 持久化保留 portal_token 与历史消息")

            clock.advance(5)
            st, b_reconn = http_json(base_url2, "POST", "/v1/portal/board/sync", {
                "device_id": dev_id,
                "device_token": dev_tok,
                "presence": "IDLE",
            })
            pend_reconn = b_reconn.get("pending_messages", [])
            check(st == 200 and len(pend_reconn) == 1 and pend_reconn[0]["id"] == off_msg_id,
                  "本体重新上线 sync 后成功拉取离线期间积压留言")

            # 8. 配对爆破防护 (10 次错误 -> 429)
            got_429 = False
            for _ in range(12):
                st_bf, _ = http_json(base_url2, "POST", "/v1/portal/mobile/pair", {
                    "device_id": "CP-NOBODY99",
                    "pair_code": "123456",
                })
                if st_bf == 429:
                    got_429 = True
                    break
            check(got_429, "连续错误配对触发 429 too_many_attempts 限流")

            print("========================================")
            print("  结果: %d 通过 / %d 失败" % (passed, failed))
            print("========================================")
            return 0 if failed == 0 else 1
        finally:
            httpd.shutdown()
            httpd.server_close()


if __name__ == "__main__":
    sys.exit(run_tests())
