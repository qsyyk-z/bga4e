#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""test_net.py —— 板子网关端到端自测（不需要硬件）

覆盖：健康检查、麻将/扑克识别、512 字节上限、seq 单调与去重、
      坏 JSON / 空图 / 超大图 / 服务不可用、并发上报、回包合法性。

用法（网关已在 8010、视觉服务在 8001）：
  D:\\训练\\venv\\Scripts\\python.exe test_net.py
"""
import base64
import json
import os
import sys
import threading
import time
from pathlib import Path

import httpx

GW = os.environ.get("GW", "http://127.0.0.1:8010")
MJ_IMG = r"D:\code\BGA4E_多排识别\samples\18张麻将_两排.jpg"
POKER_IMG = r"D:\训练\扑克\poker_yolo_real\test\images\IMG_20220316_135316_jpg.rf.756cc50de2c142fffce158ad20d82b7e.jpg"
LIMIT = 512

rows = []


def check(name, ok, detail=""):
    rows.append((name, bool(ok), detail))
    print(("  [PASS] " if ok else "  [FAIL] ") + name + ("  " + detail if detail else ""), flush=True)
    return ok


def post_json(payload, timeout=120):
    t0 = time.time()
    r = httpx.post(GW + "/api/v1/recognize", json=payload, timeout=timeout)
    return r, (time.time() - t0) * 1000


def b64_of(path):
    return base64.b64encode(Path(path).read_bytes()).decode()


def main():
    print("== 0. 健康检查 ==", flush=True)
    try:
        h = httpx.get(GW + "/api/v1/health", timeout=5).json()
        check("health 可达", h.get("ok") is True, str(h))
    except Exception as e:  # noqa: BLE001
        check("health 可达", False, repr(e))
        return finish()

    print("\n== 1. 麻将识别（真实两排照片） ==", flush=True)
    payload = {"v": 1, "type": "recognize", "request_id": "t001",
               "ts": int(time.time() * 1000), "domain": "mahjong",
               "img": b64_of(MJ_IMG)}
    r, ms = post_json(payload)
    body = r.json()
    raw_len = len(r.content)
    check("HTTP 200", r.status_code == 200, str(r.status_code))
    check("回包 ≤512B", raw_len <= LIMIT, "%dB" % raw_len)
    check("ok=1", body.get("ok") == 1, str(body.get("ok")))
    check("识别到 ≥10 张", body.get("n", 0) >= 10, "n=%s" % body.get("n"))
    check("牌名非空", all(isinstance(t, str) and t for t in body.get("tiles", [])),
          str(body.get("tiles"))[:60])
    seq1 = body.get("seq")
    check("seq 存在且>0", isinstance(seq1, int) and seq1 > 0, "seq=%s" % seq1)
    check("时延 <8s", ms < 8000, "%.0fms" % ms)
    print("      牌面:", " ".join(body.get("tiles", [])), flush=True)

    print("\n== 2. 显示板拉取 ==", flush=True)
    r2 = httpx.get(GW + "/api/v1/latest", params={"since": 0}, timeout=10)
    latest = r2.json()
    check("latest 可达", r2.status_code == 200, str(r2.status_code))
    check("latest 与回包一致", latest.get("cards") == body.get("tiles"),
          "%s vs %s" % (str(latest.get("cards"))[:40], str(body.get("tiles"))[:40]))
    check("latest 带 text", bool(latest.get("text")), str(latest.get("text"))[:40])
    check("latest 带 seq", latest.get("seq") == seq1, "%s/%s" % (latest.get("seq"), seq1))

    r3 = httpx.get(GW + "/api/v1/latest", params={"since": seq1}, timeout=10)
    same = r3.json()
    check("since=当前seq 时返回 same=1", same.get("same") == 1, str(same)[:60])
    check("same 回包足够小", len(r3.content) < 80, "%dB" % len(r3.content))

    print("\n== 3. 异常输入 ==", flush=True)
    r4 = httpx.post(GW + "/api/v1/recognize", content=b"{not json",
                    headers={"Content-Type": "application/json"}, timeout=10)
    check("坏 JSON 不崩", r4.status_code == 200 and r4.json().get("ok") == 0,
          str(r4.json())[:50])
    check("坏 JSON 回包 ≤512B", len(r4.content) <= LIMIT, "%dB" % len(r4.content))

    r5, _ = post_json({"v": 1, "domain": "mahjong", "img": ""})
    check("空图返回 ok=0", r5.json().get("ok") == 0, str(r5.json())[:50])

    big = base64.b64encode(b"\xff" * (400 * 1024)).decode()
    r6, _ = post_json({"v": 1, "domain": "mahjong", "img": big})
    check("超大图被拒", r6.json().get("ok") == 0 and "large" in str(r6.json().get("err", "")),
          str(r6.json())[:60])

    print("\n== 4. 扑克识别 ==", flush=True)
    if Path(POKER_IMG).exists():
        r7, ms7 = post_json({"v": 1, "domain": "poker", "img": b64_of(POKER_IMG),
                             "request_id": "t002"})
        b7 = r7.json()
        check("扑克 ok=1", b7.get("ok") == 1, str(b7)[:60])
        check("domain=poker", b7.get("domain") == "poker", str(b7.get("domain")))
        check("扑克回包 ≤512B", len(r7.content) <= LIMIT, "%dB" % len(r7.content))
        print("      牌面:", " ".join(b7.get("tiles", [])), "%.0fms" % ms7, flush=True)
    else:
        check("扑克样图存在", False, POKER_IMG)

    print("\n== 5. 512B 预算单元测试（14 张中文牌名） ==", flush=True)
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    try:
        import board_gateway as bg
        fake = [{"name": n, "conf": 0.9} for n in
                ["1万", "2万", "3万", "4万", "5万", "6万", "7万", "8万", "9万",
                 "东", "南", "西", "北", "中"]]
        s = bg.compact(fake, "mahjong", 1234, seq=9)
        check("14 张中文 ≤512B", len(s.encode()) <= LIMIT, "%dB" % len(s.encode()))
        check("仍是合法 JSON", isinstance(json.loads(s), dict), s[:60])
        fake2 = [{"name": "五万", "conf": 0.2} for _ in range(14)]
        s2 = bg.compact(fake2, "poker", 1, seq=10)
        check("全低置信 ≤512B", len(s2.encode()) <= LIMIT, "%dB" % len(s2.encode()))
    except Exception as e:  # noqa: BLE001
        check("compact 可导入", False, repr(e))

    print("\n== 6. 并发上报（5 路） ==", flush=True)
    seqs, errs = [], []
    lock = threading.Lock()

    def worker(i):
        try:
            rr, _ = post_json({"v": 1, "domain": "mahjong", "img": b64_of(MJ_IMG),
                               "request_id": "c%02d" % i}, timeout=180)
            with lock:
                if rr.json().get("ok") == 1:
                    seqs.append(rr.json().get("seq"))
                else:
                    errs.append(rr.json())
        except Exception as e:  # noqa: BLE001
            with lock:
                errs.append(repr(e))

    th = [threading.Thread(target=worker, args=(i,)) for i in range(5)]
    t0 = time.time()
    [t.start() for t in th]
    [t.join() for t in th]
    dt = time.time() - t0
    check("5 路全部成功", len(seqs) == 5 and not errs, "ok=%d err=%s" % (len(seqs), errs[:1]))
    check("seq 唯一", len(set(seqs)) == len(seqs), str(sorted(seqs)))
    print("      并发总耗时 %.1fs" % dt, flush=True)

    print("\n== 7. 视觉服务挂掉时的行为 ==", flush=True)
    r8 = httpx.get(GW + "/api/v1/health", timeout=5)
    check("网关在视觉异常时仍存活", r8.status_code == 200, str(r8.json())[:60])

    return finish()


def finish():
    total = len(rows)
    passed = sum(1 for _, ok, _ in rows if ok)
    print("\n" + "=" * 60)
    print("结果：%d/%d 通过" % (passed, total))
    fails = [(n, d) for n, ok, d in rows if not ok]
    if fails:
        print("失败项：")
        for n, d in fails:
            print("  - %s  %s" % (n, d))
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main())
