#!/usr/bin/env python3
"""
CyberPet AI Factory V2 + 防假冒加固 + 云端 1:1 孪生视觉闭环自动化测试。
覆盖：
  A. pubkey 不可改绑 (409)、pair/info & pair/bind 10次限流 (429)、
     CPET_FACTORY_PSK 出厂 HMAC 准入 (403)、空 device_token 禁建档 (401)、
     ack_msg_id 原地覆写脱敏 portal.db 中的 /wifi_add 与自然语言密码；
  B. Twin-Sim 3 帧 410x502 R=112 PNG 实绘、圆角越界/重叠/低对比度/无变化自动迭代修复闭环、
     单队列严格非并发串行 (peak_concurrency == 1) 与满队列 503、
     SQLite 单设备每小时 5 次限额 (429 + retry_after_sec + 跨小时恢复)。
"""

import base64
import hashlib
import hmac
import json
import os
import sqlite3
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request

from PIL import Image

THIS_DIR = os.path.dirname(os.path.abspath(__file__))
if THIS_DIR not in sys.path:
    sys.path.insert(0, THIS_DIR)

from server import create_server
import ai_twin_sim


class FakeClock:
    def __init__(self, initial=1760000000):
        self.now = int(initial)
        self._lock = threading.Lock()

    def __call__(self):
        with self._lock:
            return self.now

    def advance(self, seconds):
        with self._lock:
            self.now += int(seconds)


def sign_factory_auth(hmac_secret, device_id):
    return hmac.new(
        hmac_secret.encode("utf-8"),
        device_id.strip().encode("utf-8"),
        hashlib.sha256,
    ).hexdigest()


def http_json(base_url, method, path, body=None, headers=None):
    hdrs = dict(headers or {})
    data = None
    if body is not None:
        data = json.dumps(body, ensure_ascii=False).encode("utf-8")
        hdrs.setdefault("Content-Type", "application/json; charset=utf-8")
    req = urllib.request.Request(base_url + path, data=data, headers=hdrs, method=method)
    try:
        with urllib.request.urlopen(req, timeout=10) as resp:
            return resp.status, json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as exc:
        return exc.code, json.loads(exc.read().decode("utf-8"))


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

    print("========================================")
    print("  CyberPet 安全加固 + AI Factory V2 测试")
    print("========================================")

    # ── Part 1: 安全加固（pubkey 锁定、loc 限流、CPET_FACTORY_PSK、空 token 禁建档、DB 原地擦除密码） ──
    with tempfile.TemporaryDirectory() as tmp1:
        hmac_secret = "demo_unit_test_hmac_key_revA3"
        clock1 = FakeClock()
        db1 = os.path.join(tmp1, "portal.db")
        httpd1, _ = create_server(
            host="127.0.0.1",
            port=0,
            friends_path=os.path.join(tmp1, "friends.json"),
            clock_fn=clock1,
            portal_db_path=db1,
            factory_psk=hmac_secret,
        )
        url1 = "http://127.0.0.1:%d" % httpd1.server_address[1]
        threading.Thread(target=httpd1.serve_forever, daemon=True).start()

        try:
            pk_a1 = base64.b64encode(b"A1" * 16).decode("ascii")
            pk_a2 = base64.b64encode(b"A2" * 16).decode("ascii")
            pk_b = base64.b64encode(b"BB" * 16).decode("ascii")

            # 1a. 未携带出厂 HMAC 被拒绝 (403 untrusted_device)
            st, r_nofac = http_json(url1, "POST", "/v1/loc/pair/create", {
                "device_id": "CP-FAKE001",
                "device_token": "tok_fake_123456",
                "pet_name": "假猫",
                "pubkey": pk_a1,
            })
            check(st == 403 and r_nofac.get("error") == "untrusted_device",
                  "/v1/loc/pair/create 无 X-Factory-Auth 返回 403 untrusted_device")

            st, r_p_nofac = http_json(url1, "POST", "/v1/portal/board/sync", {
                "device_id": "CP-FAKE001",
                "device_token": "tok_fake_123456",
            })
            check(st == 403 and r_p_nofac.get("error") == "untrusted_device",
                  "/v1/portal/board/sync 无 X-Factory-Auth 返回 403 untrusted_device")

            # 1b. 空 device_token 注册/接管在 portal.py 严格拒绝 (401)
            st, r_empty_tok = http_json(
                url1, "POST", "/v1/portal/board/sync",
                {"device_id": "CP-REAL001", "device_token": ""},
                headers={"X-Factory-Auth": sign_factory_auth(hmac_secret, "CP-REAL001")},
            )
            check(st == 401 and r_empty_tok.get("error") == "invalid_token",
                  "portal/board/sync 严格禁止空 device_token 注册建档 (401)")

            # 1c. 合法出厂 HMAC 注册 + pubkey 不可改绑 (409 pubkey_locked)
            dev_a_id, dev_a_tok = "CP-REAL001", "tok_real_a_123456"
            st, r_ok_a = http_json(
                url1, "POST", "/v1/loc/pair/create",
                {"device_id": dev_a_id, "device_token": dev_a_tok, "pet_name": "真猫A", "pubkey": pk_a1},
                headers={"X-Factory-Auth": sign_factory_auth(hmac_secret, dev_a_id)},
            )
            code_a = r_ok_a.get("pair_code", "")
            check(st == 200 and len(code_a) == 6, "持合法 X-Factory-Auth 注册并生成配对码")

            st, r_ovw = http_json(
                url1, "POST", "/v1/loc/pair/create",
                {"device_id": dev_a_id, "device_token": dev_a_tok, "pet_name": "真猫A", "pubkey": pk_a2},
            )
            check(st == 409 and r_ovw.get("error") == "pubkey_locked",
                  "已绑定 pubkey 禁止通过 pair/create 改绑覆盖 (409 pubkey_locked)")

            # 1d. pair/info 与 pair/bind 10 次失败 -> 429 爆破限流
            dev_b_id, dev_b_tok = "CP-REAL002", "tok_real_b_123456"
            http_json(
                url1, "POST", "/v1/loc/sync",
                {"device_id": dev_b_id, "device_token": dev_b_tok, "pubkey": pk_b, "mode": "e2ee"},
                headers={"X-Factory-Auth": sign_factory_auth(hmac_secret, dev_b_id)},
            )
            got_info_429 = False
            for _ in range(12):
                sti, _ = http_json(url1, "POST", "/v1/loc/pair/info", {
                    "device_id": dev_b_id, "device_token": dev_b_tok, "pair_code": "000000",
                })
                if sti == 429:
                    got_info_429 = True
                    break
            check(got_info_429, "/v1/loc/pair/info 连续失败 10 次触发 429 too_many_attempts")

            got_bind_429 = False
            for _ in range(3):
                stb, _ = http_json(url1, "POST", "/v1/loc/pair/bind", {
                    "device_id": dev_b_id, "device_token": dev_b_tok, "pair_code": "000000", "pubkey": pk_b,
                })
                if stb == 429:
                    got_bind_429 = True
                    break
            check(got_bind_429, "/v1/loc/pair/bind 共享配对失败计数触发 429 限流")

            # 1e. Portal Wi-Fi 原地脱敏覆写 (ack_msg_id 后 DB 无明文残留，含自然语言)
            p_did, p_tok = "CP-WIFIDB1", "tok_wifidb_123456"
            st, r_bs = http_json(
                url1, "POST", "/v1/portal/board/sync",
                {"device_id": p_did, "device_token": p_tok, "presence": "IDLE"},
                headers={"X-Factory-Auth": sign_factory_auth(hmac_secret, p_did)},
            )
            p_code = r_bs.get("pair_code", "")
            _, r_mp = http_json(url1, "POST", "/v1/portal/mobile/pair", {
                "device_id": p_did, "pair_code": p_code,
            })
            ptok = r_mp["portal_token"]
            hdr_m = {"Authorization": "Bearer " + ptok}

            secret1, secret2 = "DormSecret777", "HomePlain999"
            _, rs1 = http_json(url1, "POST", "/v1/portal/mobile/send", {
                "content": '/wifi_add ssid="Dorm 5G" pass="%s" prio=0' % secret1,
            }, headers=hdr_m)
            _, rs2 = http_json(url1, "POST", "/v1/portal/mobile/send", {
                "content": "请帮我连接WiFi Home5G 密码 %s，谢谢" % secret2,
            }, headers=hdr_m)
            last_w_id = rs2["user_message"]["id"]
            check(secret2 not in json.dumps(rs2, ensure_ascii=False),
                  "自然语言“连接WiFi ... 密码 ...”在 /mobile/send 返回即刻脱敏")

            # 板子拉取并确认 ack_msg_id
            st, r_bp = http_json(url1, "POST", "/v1/portal/board/sync", {
                "device_id": p_did, "device_token": p_tok, "presence": "IDLE",
            })
            check(st == 200 and len(r_bp.get("pending_messages", [])) == 2
                  and secret1 in r_bp["pending_messages"][0]["content"]
                  and secret2 in r_bp["pending_messages"][1]["content"],
                  "未 ack 前板子可正常拉取完整配网明文指令")

            http_json(url1, "POST", "/v1/portal/board/sync", {
                "device_id": p_did, "device_token": p_tok, "ack_msg_id": last_w_id,
            })

            # 直接查 SQLite portal.db 确认已原地覆写
            conn = sqlite3.connect(db1)
            db_texts = [r[0] for r in conn.execute("SELECT content FROM portal_messages WHERE device_id = ?", (p_did,)).fetchall()]
            conn.close()
            joined_db = "\n".join(db_texts)
            check(secret1 not in joined_db and secret2 not in joined_db and "******" in joined_db,
                  "ack_msg_id 确认后 portal.db 中 /wifi_add 与自然语言密码原地覆写脱敏")
        finally:
            httpd1.shutdown()
            httpd1.server_close()

    # ── Part 2: 云端 Twin-Sim VLM 视觉自调优闭环 + 严格串行队列 + 每小时 5 次限额 ──
    with tempfile.TemporaryDirectory() as tmp2:
        clock2 = FakeClock()
        sim_out = os.path.join(tmp2, "sim_frames")
        db2 = os.path.join(tmp2, "portal.db")

        # 构造故意含 4 种典型缺陷的初始生成器，验证云端孪生自检器能否全量抓出并在第 1 轮修复
        def buggy_generator(prompt_text):
            if "SLOW_SERIAL_TEST" in prompt_text:
                time.sleep(0.15)
            return {
                "format": "cpet-dsl",
                "version": 2,
                "name": "buggy_demo",
                "state": {"msg": "测试文本"},
                "events": {},  # 缺陷1: 无交互变化 (no_visual_change)
                "elements": [
                    {"id": "bg", "type": "card", "x": 24, "y": 54, "w": 362, "h": 346},
                    # 缺陷2: 撞入左上 R=112 物理圆角 (corner_clip)
                    {"id": "bad_corner", "type": "hero", "x": 4, "y": 8, "w": 180, "h": 40,
                     "text": "左上圆角越界标题", "tier": "title", "color": "#F8FAFC", "with_card": True},
                    # 缺陷3+4: 与下一元素完全重叠 (overlap) 且低对比度 (low_contrast)
                    {"id": "bad_overlap_a", "type": "text", "x": 60, "y": 180, "w": 240, "h": 50,
                     "text": "重叠文字A：{msg}", "tier": "body", "color": "#111827", "with_card": True},
                    {"id": "bad_overlap_b", "type": "button", "x": 60, "y": 195, "w": 240, "h": 48,
                     "label": "撞车按钮B", "bg": "#151D2B", "fg": "#1E293B"},
                ],
            }

        httpd2, _ = create_server(
            host="127.0.0.1",
            port=0,
            friends_path=os.path.join(tmp2, "friends.json"),
            clock_fn=clock2,
            portal_db_path=db2,
            ai_hourly_limit=5,
            ai_max_queue=4,
            ai_sim_out_root=sim_out,
            ai_generator_fn=buggy_generator,
            ai_max_rounds=2,
        )
        url2 = "http://127.0.0.1:%d" % httpd2.server_address[1]
        threading.Thread(target=httpd2.serve_forever, daemon=True).start()

        try:
            ai_did, ai_tok = "CP-AIFAC01", "tok_aifac_123456"
            # 先正常建档 1 台设备
            http_json(url2, "POST", "/v1/portal/board/sync", {
                "device_id": ai_did, "device_token": ai_tok, "presence": "IDLE",
            })

            # 2a. 提交带故意缺陷的任务，验证 3 帧 PNG 真实渲染 + 自动迭代自修闭环
            st, r_sub = http_json(url2, "POST", "/v1/ai/build_job", {
                "device_id": ai_did,
                "device_token": ai_tok,
                "prompt": "帮我做一个番茄钟卡片",
            })
            job1 = r_sub.get("job_id", "")
            check(st == 202 and job1.startswith("job_") and r_sub.get("hourly_remaining") == 4,
                  "POST /v1/ai/build_job 提交成功并返回 job_id 与剩余配额 4")

            job_res = None
            for _ in range(60):
                st_g, r_get = http_json(
                    url2, "GET", "/v1/ai/build_job/%s?device_id=%s" % (job1, ai_did),
                    headers={"X-Device-Token": ai_tok},
                )
                if st_g == 200 and r_get.get("status") in ("done", "failed"):
                    job_res = r_get
                    break
                time.sleep(0.05)

            check(job_res is not None and job_res.get("status") == "done"
                  and job_res.get("stage") == "done"
                  and job_res.get("passed") is True
                  and job_res.get("visual_score", 0) >= 85
                  and job_res.get("round", 0) >= 1
                  and 100 < job_res.get("bundle_bytes", 0) < 12288,
                  "云端 Twin-Sim 抓出 Round 0 缺陷并自动迭代修复至验收通过 (score=%s, round=%s, %s B)" % (
                      job_res and job_res.get("visual_score"),
                      job_res and job_res.get("round"),
                      job_res and job_res.get("bundle_bytes"),
                  ))

            s3_dsl = (job_res or {}).get("s3_dsl_json") or {}
            twin_rep = (job_res or {}).get("twin_report") or {}
            check(
                s3_dsl.get("format") == "cpet-dsl"
                and s3_dsl.get("version") == 2
                and bool(s3_dsl.get("app_id")) and len(s3_dsl.get("app_id", "")) < 24
                and bool(s3_dsl.get("name"))
                and bool(s3_dsl.get("summary"))
                and isinstance(s3_dsl.get("code"), list) and len(s3_dsl.get("code")) > 0
                and 50 < job_res.get("s3_dsl_bytes", 0) < 8192
                and twin_rep.get("hw_stimuli_passed") is True
                and twin_rep.get("security_violations") == 0
                and twin_rep.get("pixel_changed") is True,
                "输出 S3 原生 s3_dsl_json (<8KB: %s B) 与 BoardTwin twin_report (hw_pass=%s)" % (
                    job_res and job_res.get("s3_dsl_bytes"),
                    twin_rep.get("hw_stimuli_passed"),
                ),
            )

            # 校验磁盘上真实生成的 3 帧 410x502 PNG + R=112 黑角遮罩 + contact_sheet
            r0_f0 = os.path.join(sim_out, job1, "round_0", "frame_0.png")
            r1_f0 = os.path.join(sim_out, job1, "round_1", "frame_0.png")
            r1_f1 = os.path.join(sim_out, job1, "round_1", "frame_1.png")
            r1_f2 = os.path.join(sim_out, job1, "round_1", "frame_2.png")
            r1_sheet = os.path.join(sim_out, job1, "round_1", "contact_sheet.png")
            files_ok = all(os.path.isfile(p) for p in (r0_f0, r1_f0, r1_f1, r1_f2, r1_sheet))
            img_geom_ok = False
            if files_ok:
                with Image.open(r1_f0) as im0, Image.open(r1_f1) as im1:
                    img_geom_ok = (
                        im0.size == (410, 502)
                        and im0.getpixel((0, 0)) == (0, 0, 0)
                        and im0.getpixel((409, 501)) == (0, 0, 0)
                        and list(im0.getdata()) != list(im1.getdata())
                    )
            check(files_ok and img_geom_ok,
                  "真实生成 3 帧 410x502 PNG + R=112 四角黑框遮罩 + 拼图，且 Frame0/1 视觉变化真实")

            # 2b. 连续快速提交 3 个耗时任务，验证单队列严格非并发串行执行 + 每小时 5 次限额
            burst_jobs = []
            for idx in range(3):
                stb, rb = http_json(url2, "POST", "/v1/ai/build_job", {
                    "device_id": ai_did,
                    "device_token": ai_tok,
                    "prompt": "SLOW_SERIAL_TEST 任务 %d" % idx,
                })
                if stb == 202:
                    burst_jobs.append(rb["job_id"])
            check(len(burst_jobs) == 3, "连续提交第 2/3/4 次任务入单队列成功")

            # 等待 3 个串行任务全部结束
            all_done = False
            for _ in range(100):
                done_cnt = 0
                for jid in burst_jobs:
                    _, rg = http_json(
                        url2, "GET", "/v1/ai/build_job/%s?device_id=%s" % (jid, ai_did),
                        headers={"X-Device-Token": ai_tok},
                    )
                    if rg.get("status") == "done":
                        done_cnt += 1
                if done_cnt == len(burst_jobs):
                    all_done = True
                    break
                time.sleep(0.05)
            check(all_done and httpd2.ai_factory.peak_concurrency == 1,
                  "单队列严格非并发串行执行验证通过 (peak_concurrency=%d)" % httpd2.ai_factory.peak_concurrency)

            # 第 5 次应成功，第 6 次同小时内触发 429 hourly_quota_exceeded
            st5, r5 = http_json(url2, "POST", "/v1/ai/build_job", {
                "device_id": ai_did, "device_token": ai_tok, "prompt": "第5次合法请求",
            })
            check(st5 == 202 and r5.get("hourly_remaining") == 0,
                  "同小时第 5 次构建请求通过且 remaining=0")

            st6, r6 = http_json(url2, "POST", "/v1/ai/build_job", {
                "device_id": ai_did, "device_token": ai_tok, "prompt": "第6次超限请求",
            })
            check(st6 == 429 and r6.get("error") == "hourly_quota_exceeded" and r6.get("retry_after_sec", 0) > 0,
                  "同小时第 6 次触发 429 hourly_quota_exceeded 与 retry_after_sec")

            # 跨小时推进 FakeClock (+3601s)，限额自动恢复
            clock2.advance(3601)
            st7, r7 = http_json(url2, "POST", "/v1/ai/build_job", {
                "device_id": ai_did, "device_token": ai_tok, "prompt": "跨小时恢复请求",
            })
            check(st7 == 202 and r7.get("hourly_remaining") == 4,
                  "推进时钟 3601s 后每小时限额自动重置")

            # 鉴权隔离：另一台设备不能偷窥 job1
            other_did, other_tok = "CP-OTHER02", "tok_other_123456"
            http_json(url2, "POST", "/v1/portal/board/sync", {
                "device_id": other_did, "device_token": other_tok, "presence": "IDLE",
            })
            st_steal, r_steal = http_json(
                url2, "GET", "/v1/ai/build_job/%s?device_id=%s" % (job1, other_did),
                headers={"X-Device-Token": other_tok},
            )
            check(st_steal == 403 and r_steal.get("error") == "forbidden_job",
                  "跨设备越权查询他人 AI build_job 返回 403 forbidden_job")
        finally:
            httpd2.shutdown()
            httpd2.server_close()

    # ── Part 3: 默认生成器 + BoardTwin 分类激励闭环 (摇晃 / 环境校园 / 点击) ──
    with tempfile.TemporaryDirectory() as tmp3:
        clock3 = FakeClock()
        httpd3, _ = create_server(
            host="127.0.0.1",
            port=0,
            friends_path=os.path.join(tmp3, "friends.json"),
            clock_fn=clock3,
            portal_db_path=os.path.join(tmp3, "portal.db"),
            ai_hourly_limit=5,
            ai_max_queue=4,
            ai_sim_out_root=os.path.join(tmp3, "sim3"),
            ai_generator_fn=None,
            ai_max_rounds=2,
        )
        url3 = "http://127.0.0.1:%d" % httpd3.server_address[1]
        threading.Thread(target=httpd3.serve_forever, daemon=True).start()
        try:
            d3, tok3 = "CP-TWINHW3", "tok_twinhw3_123456"
            http_json(url3, "POST", "/v1/portal/board/sync", {
                "device_id": d3, "device_token": tok3, "presence": "IDLE",
            })

            cases = [
                ("摇一摇幸运骰子", "QMI8658A_shake", True),
                ("校园温湿度气压楼层仪表", "DPS368_SHT40_ATGM336H", False),
                ("点击计数小助手", "CST820_tap", False),
            ]
            for prompt_txt, expected_stim, expect_shake in cases:
                st_p, r_p = http_json(url3, "POST", "/v1/ai/build_job", {
                    "device_id": d3, "device_token": tok3, "prompt": prompt_txt,
                })
                jid = r_p.get("job_id", "")
                res_j = None
                for _ in range(80):
                    stg, rg = http_json(
                        url3, "GET", "/v1/ai/build_job/%s?device_id=%s" % (jid, d3),
                        headers={"X-Device-Token": tok3},
                    )
                    if stg == 200 and rg.get("stage") in ("done", "failed"):
                        res_j = rg
                        break
                    time.sleep(0.05)

                tr = (res_j or {}).get("twin_report") or {}
                dsl = (res_j or {}).get("s3_dsl_json") or {}
                periph = tr.get("peripherals_triggered") or {}
                cond = (
                    st_p == 202
                    and res_j is not None
                    and res_j.get("status") == "done"
                    and res_j.get("passed") is True
                    and res_j.get("llm_mode") in ("remote_llm", "local_fallback")
                    and res_j.get("vlm_mode") in ("remote_vlm", "heuristic_bbox")
                    and "llm_error" in res_j
                    and tr.get("hw_stimuli_passed") is True
                    and tr.get("security_violations") == 0
                    and tr.get("pixel_changed") is True
                    and expected_stim in (tr.get("stimuli_injected") or [])
                    and periph.get("dldo1_motor_events", 0) >= 1
                    and (not expect_shake or periph.get("imu_shakes", 0) >= 1)
                    and dsl.get("format") == "cpet-dsl"
                    and isinstance(dsl.get("code"), list) and len(dsl.get("code")) > 0
                    and 50 < res_j.get("s3_dsl_bytes", 0) < 8192
                )
                check(
                    cond,
                    "BoardTwin 整板闭环[%s]: stim=%s, motor=%s, s3_dsl=%s B, score=%s" % (
                        prompt_txt, expected_stim, periph.get("dldo1_motor_events"),
                        res_j and res_j.get("s3_dsl_bytes"), tr.get("visual_score"),
                    ),
                )
        finally:
            httpd3.shutdown()
            httpd3.server_close()

    # ── Part 4: ai_twin_sim 环境变量回退、llm_mode/vlm_mode 显式标识与 Case A 三帧状态区分 ──
    env_keys = ("LLM_API_KEY", "CPET_LLM_API_KEY", "DEEPSEEK_API_KEY", "LLM_API_URL", "CPET_LLM_API_URL",
                "VLM_API_KEY", "CPET_VLM_API_KEY", "VLM_API_URL", "CPET_VLM_API_URL")
    saved_env = {k: os.environ.get(k) for k in env_keys}
    try:
        for k in env_keys:
            os.environ.pop(k, None)
        os.environ["DEEPSEEK_API_KEY"] = "sk-test-deepseek-only"
        k1, u1, _ = ai_twin_sim._resolve_llm_config()
        os.environ["CPET_LLM_API_KEY"] = "sk-test-cpet"
        k2, u2, _ = ai_twin_sim._resolve_llm_config()
        os.environ["LLM_API_KEY"] = "sk-test-primary"
        k3, u3, _ = ai_twin_sim._resolve_llm_config()
        os.environ["CPET_VLM_API_KEY"] = "vlm-cpet-tok"
        vk, _, _ = ai_twin_sim._resolve_vlm_config()
        check(
            k1 == "sk-test-deepseek-only" and u1 == "https://api.deepseek.com/chat/completions"
            and k2 == "sk-test-cpet" and u2 == "https://api.deepseek.com/chat/completions"
            and k3 == "sk-test-primary" and u3 == "https://api.deepseek.com/chat/completions"
            and vk == "vlm-cpet-tok",
            "LLM/VLM 环境变量回退链 (LLM_API_KEY->CPET_LLM_API_KEY->DEEPSEEK_API_KEY + 默认 DeepSeek URL) 通过",
        )
    finally:
        for k, v in saved_env.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v

    for k in ("LLM_API_KEY", "CPET_LLM_API_KEY", "DEEPSEEK_API_KEY", "VLM_API_KEY", "CPET_VLM_API_KEY"):
        saved_env.setdefault(k, os.environ.get(k))
    saved_loop = {k: os.environ.pop(k, None) for k in ("LLM_API_KEY", "CPET_LLM_API_KEY", "DEEPSEEK_API_KEY", "VLM_API_KEY", "CPET_VLM_API_KEY")}
    try:
        sim_case_a = ai_twin_sim.run_twin_sim_loop("摇一摇幸运骰子")
        r_a = ai_twin_sim.render_skill_frames(sim_case_a["skill_bundle"])
        st_a = r_a.get("states") or []
        d0 = st_a[0].get("dice") if len(st_a) > 0 else None
        d1 = st_a[1].get("dice") if len(st_a) > 1 else None
        d2 = st_a[2].get("dice") if len(st_a) > 2 else None
        check(
            sim_case_a.get("llm_mode") == "local_fallback"
            and sim_case_a.get("vlm_mode") == "heuristic_bbox"
            and sim_case_a.get("passed") is True
            and len(st_a) == 3 and len({d0, d1, d2}) == 3,
            "Case A 三帧主数值真实区分 (%s -> %s -> %s) 且显式回报 llm_mode/vlm_mode" % (d0, d1, d2),
        )

        # Part 5: 番茄钟(toggle running + on_tick + if/then + calc) 三帧推演 + 环内嵌套免误杀 + 分类与语义编译 + llm_error 透传
        import ai_factory_v2
        pomo_skill = {
            "format": "cpet-dsl",
            "version": 2,
            "name": "番茄专注时钟",
            "state": {"focus_min": 25, "remain_sec": 1500, "running": False, "progress": 0},
            "events": {
                "on_tap": [{"op": "toggle", "var": "running"}],
                "on_shake": [{"op": "set", "var": "remain_sec", "value": 1500}],
                "on_tick": [{
                    "if": {"var": "running", "eq": True},
                    "then": [
                        {"op": "dec", "var": "remain_sec", "by": 1},
                        {"op": "set", "var": "progress", "value": "calc(100 - remain_sec * 100 / (focus_min * 60))"},
                        {"if": {"var": "remain_sec", "lte": 0}, "then": [{"op": "vibrate", "ms": 200}, {"op": "led", "rgb": [0, 255, 0], "ms": 1000}]},
                    ],
                }],
            },
            "elements": [
                {"id": "c0", "type": "card", "x": 24, "y": 52, "w": 362, "h": 340, "bg": "#131A26", "border": "#24344D"},
                {"id": "t0", "type": "hero", "tier": "title", "x": 44, "y": 62, "w": 322, "h": 32, "text": "番茄专注", "color": "#38BDF8"},
                {"id": "a0", "type": "arc", "x": 105, "y": 108, "w": 200, "h": 200, "val_var": "progress", "color": "#38BDF8", "stroke_px": 14},
                {"id": "o0", "type": "orb", "x": 160, "y": 163, "w": 90, "h": 90, "glow_var": "running", "color": "#34D399"},
                {"id": "s0", "type": "text", "tier": "body", "x": 44, "y": 318, "w": 322, "h": 26, "text": "剩余 {remain_sec} 秒", "color": "#94A3B8"},
                {"id": "b0", "type": "button", "x": 115, "y": 350, "w": 180, "h": 36, "label": "开始/暂停", "bg": "#38BDF8", "fg": "#052028"},
            ],
        }
        pomo_render = ai_twin_sim.render_skill_frames(pomo_skill)
        pomo_crit = ai_twin_sim.critique_frames(pomo_render, "做一个番茄专注时钟")
        is_shk1, is_env1, is_tmr1 = ai_factory_v2._classify_prompt_and_skill("做一个番茄专注时钟，倒计时结束亮绿灯", pomo_skill)
        pomo_dsl = ai_factory_v2.build_s3_dsl_json("做一个番茄专注时钟，倒计时结束轻震动并亮绿灯", pomo_skill, job_id="t_pomo")
        pomo_dsl_txt = json.dumps(pomo_dsl, ensure_ascii=False)
        check(
            pomo_render["states"][1]["remain_sec"] < 1500
            and pomo_render["states"][1]["progress"] > 0
            and pomo_crit["passed"] is True and pomo_crit["score"] >= 85
            and (is_tmr1 and not is_shk1 and not is_env1)
            and "摇一摇掷骰子" not in pomo_dsl_txt
            and "番茄专注" in pomo_dsl_txt
            and "[0, 255, 0]" in pomo_dsl_txt,
            "番茄钟 on_tick 推演 + 环内 orb 免误杀 (score=%s) + 防错分类 + 绿灯语义 DSL 通过" % pomo_crit["score"],
        )

        blindbox_skill = {
            "format": "cpet-dsl",
            "version": 2,
            "name": "摇一摇情绪盲盒",
            "state": {"luck": 0, "fortune": "轻摇抽签", "glow": 0.35},
            "events": {
                "on_shake": [
                    {"op": "rand", "var": "luck", "min": 1, "max": 5},
                    {"op": "vibrate", "ms": 90, "level": 2},
                    {"op": "led", "rgb": [255, 180, 60], "ms": 120},
                    {"op": "vibrate", "ms": 90, "level": 2},
                    {"op": "led", "rgb": [120, 220, 255], "ms": 160},
                    {"op": "fmt", "var": "fortune", "template": "好运签 {luck}"},
                ],
                "on_tick": [{"op": "set", "var": "glow", "value": 0.35}],
            },
            "elements": [
                {"id": "c0", "type": "card", "x": 24, "y": 52, "w": 362, "h": 340},
                {"id": "t0", "type": "hero", "tier": "title", "x": 44, "y": 62, "w": 322, "h": 32, "text": "情绪盲盒"},
                {"id": "a0", "type": "arc", "x": 105, "y": 110, "w": 180, "h": 180, "val_var": "luck", "color": "#FB7185"},
                {"id": "o0", "type": "orb", "x": 155, "y": 160, "w": 80, "h": 80, "glow_var": "glow", "color": "#FBBF24"},
                {"id": "f0", "type": "text", "tier": "body", "x": 44, "y": 300, "w": 322, "h": 28, "text_var": "fortune"},
                {"id": "b0", "type": "button", "x": 115, "y": 338, "w": 180, "h": 40, "label": "再摇一次"},
            ],
        }
        is_shk2, is_env2, is_tmr2 = ai_factory_v2._classify_prompt_and_skill("做一个摇一摇情绪盲盒，摇晃后随机抽今日好运签，伴随双次震动和彩色灯效", blindbox_skill)
        box_dsl = ai_factory_v2.build_s3_dsl_json("做一个摇一摇情绪盲盒，摇晃后随机抽今日好运签，伴随双次震动和彩色灯效", blindbox_skill, job_id="t_box")
        vib_ops = [op for op in box_dsl["code"] if op.get("op") == "vibrate"]
        led_ops = [op for op in box_dsl["code"] if op.get("op") in ("led_set", "led_flash")]
        box_txt = json.dumps(box_dsl, ensure_ascii=False)
        check(
            (is_shk2 and not is_tmr2 and not is_env2)
            and "摇一摇掷骰子" not in box_txt
            and "好运签" in box_txt
            and len(vib_ops) == 2 and len(led_ops) >= 2,
            "情绪盲盒防误判 + 双次震动(%d) + 多色灯效(%d) + 好运签语义 DSL 通过" % (len(vib_ops), len(led_ops)),
        )

        # 验证字符串条件表达式("running && remain_sec > 0") + 裸算式 + 空字符串 val_var 防崩溃
        ds_pomo_style = {
            "format": "cpet-dsl",
            "version": 2,
            "name": "番茄专注",
            "state": {"focus_min": 25, "remain_sec": 1500, "running": False, "progress": 0, "status_text": "待开始", "empty_val": ""},
            "events": {
                "on_tap": [
                    {"op": "toggle", "var": "running"},
                    {"op": "if", "cond": "running", "then": [{"op": "set", "var": "status_text", "value": "专注中"}], "else": [{"op": "set", "var": "status_text", "value": "已暂停"}]},
                ],
                "on_tick": [
                    {"op": "if", "cond": "running && remain_sec > 0", "then": [
                        {"op": "dec", "var": "remain_sec", "value": 1},
                        {"op": "set", "var": "progress", "value": "100 - (remain_sec * 100 / (focus_min * 60))"},
                    ]},
                ],
            },
            "elements": [
                {"id": "c0", "type": "card", "x": 24, "y": 52, "w": 362, "h": 340},
                {"id": "t0", "type": "hero", "tier": "title", "x": 44, "y": 62, "w": 322, "h": 30, "text": "番茄专注"},
                {"id": "a0", "type": "arc", "x": 145, "y": 100, "w": 120, "h": 120, "val_var": "progress"},
                {"id": "b1", "type": "bar", "x": 64, "y": 230, "w": 282, "h": 14, "val_var": "empty_val"},
                {"id": "s0", "type": "text", "tier": "body", "x": 44, "y": 260, "w": 322, "h": 24, "text": "剩余 {remain_sec/60}:{remain_sec%60} · {status_text}"},
                {"id": "b0", "type": "button", "x": 115, "y": 320, "w": 180, "h": 42, "label": "开始/暂停"},
            ],
        }
        ds_r = ai_twin_sim.render_skill_frames(ds_pomo_style)
        ds_c = ai_twin_sim.critique_frames(ds_r, "番茄专注时钟")
        interp_ok = ai_twin_sim._interp_text("剩余 {remain_sec/60}:{remain_sec%60}", {"remain_sec": 1500}) == "剩余 25:00"
        check(
            ds_r["states"][1]["remain_sec"] < 1500
            and ds_r["states"][1]["progress"] > 0
            and ds_r["states"][1]["status_text"] == "专注中"
            and interp_ok
            and ds_c["passed"] is True,
            "LLM 字符串条件(op=if/cond) + 裸算式 + {remain_sec/60}:{remain_sec%%60} 插值 + 空串 val_var 通过 (score=%s)" % ds_c["score"],
        )

        # 验证 LLM 调用失败时记录 llm_error 且绝不泄露 key
        os.environ["LLM_API_KEY"] = "sk-never-leak-this-secret"
        os.environ["LLM_API_URL"] = "http://127.0.0.1:1/invalid_llm"
        err_res = ai_twin_sim.run_twin_sim_loop("测试失败透传", max_rounds=0)
        os.environ.pop("LLM_API_KEY", None)
        os.environ.pop("LLM_API_URL", None)
        check(
            err_res.get("llm_mode") == "local_fallback"
            and bool(err_res.get("llm_error"))
            and "sk-never-leak" not in str(err_res.get("llm_error")),
            "LLM 调用失败透传 llm_error (%s) 且绝不泄露 key" % err_res.get("llm_error"),
        )
    finally:
        for k, v in saved_loop.items():
            if v is not None:
                os.environ[k] = v

    print("========================================")
    print("  结果: %d 通过 / %d 失败" % (passed, failed))
    print("========================================")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(run_tests())
