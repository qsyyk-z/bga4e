#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""board_gateway.py v2 —— 板子入口（默认 8010）

板子 → 本服务：  POST /api/v1/recognize   （JSON + base64 JPEG）
显示板 → 本服务：GET  /api/v1/latest?since=<seq>   增量拉取
                GET  /api/v1/health
                GET  /api/v1/debug/last.jpg

硬约束：
  * 摄像头板回包 ≤ 512 字节（固件 RESP_MAX=512，超了会被截断成半截 JSON）
  * seq 单调递增，显示板据此去重，避免重复播报
  * 任何失败都返回 ok:0 + err，绝不断连接

启动：
  D:\\训练\\venv\\Scripts\\python.exe -m uvicorn board_gateway:app \
      --host 0.0.0.0 --port 8010 --app-dir D:\\code\\bga4e_ref\\vision_service
"""
import asyncio
import base64
import json
import os
import threading
import time
from pathlib import Path

import httpx
from fastapi import FastAPI, Request
from fastapi.responses import (HTMLResponse, JSONResponse, Response,
                               StreamingResponse)

VISION = os.environ.get("VISION_URL", "http://127.0.0.1:8001")
BACKEND = os.environ.get("BACKEND_URL", "http://127.0.0.1:8000")
GAME_ID = os.environ.get("BGA4E_GAME_ID", "").strip()
RUNTIME = Path(__file__).resolve().parent / "runtime"
RUNTIME.mkdir(parents=True, exist_ok=True)

# ---- 实时预览用：内存里保留最新一帧 + 序号（MJPEG 只在有新帧时推送）----
_FRAME = {"seq": 0, "jpg": b"", "ts": 0.0, "frames": 0}


def _set_frame(raw: bytes) -> None:
    _FRAME["seq"] += 1
    _FRAME["jpg"] = raw
    _FRAME["ts"] = time.time()
    _FRAME["frames"] += 1


RESP_LIMIT = 1400         # 固件 RESP_MAX=1536，留 136B 余量；20 张牌名也放得下
LOW_CONF = 0.6            # 低置信阈值
MAX_UPLOAD = 512 * 1024   # 单帧上限（base64 解码后）

# 只认标准 34 张：万/条/筒 1-9 + 东南西北中发白（分类器还有 8 张花牌，一律丢弃）
MAHJONG_STD = {f"{n}{s}" for s in ("万", "条", "筒") for n in range(1, 10)} | {
    "东", "南", "西", "北", "中", "发", "白"}

# ---- 扑克名归一化：把“3黑 / 3黑桃 / 黑桃3 / 3♠ / ♠3”都折成 点数+花色 ----
# 显示板手牌用的是“3黑 / A红”，识别结果是“3黑桃 / A红心”，
# 只按字符串比对永远对不上，这里统一成“点数+花色字母”再比。
_SUIT_KEY = {
    "黑": "S", "黑桃": "S", "♠": "S",
    "红": "H", "红心": "H", "红桃": "H", "♥": "H",
    "梅": "C", "梅花": "C", "草花": "C", "♣": "C",
    "方": "D", "方片": "D", "方块": "D", "♦": "D",
}
_RANK_KEY = {"2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K", "A"}


def _poker_key(name: str) -> str:
    t = str(name or "").strip().upper().replace(" ", "")
    if not t:
        return ""
    if "小王" in t:
        return "JOKER-S"
    if "大王" in t:
        return "JOKER-B"
    for cut in range(1, len(t)):
        a, b = t[:cut], t[cut:]
        if a in _SUIT_KEY and b in _RANK_KEY:
            return b + _SUIT_KEY[a]
        if b in _SUIT_KEY and a in _RANK_KEY:
            return a + _SUIT_KEY[b]
    return t


def _split_csv(text: str):
    if not text:
        return []
    for sep in ("，", "、", "；", ";", "|", "/"):
        text = text.replace(sep, ",")
    return [s.strip() for s in text.split(",") if s.strip()]

# 区域分界（和 vision_service/app.py 同一个环境变量，预览页把线画在这些比例上）
# 只识别手牌区；弃牌区不读（弃牌全部靠语音报）
HAND_Y = float(os.environ.get("BGA4E_HAND_Y", "0.55"))

app = FastAPI(title="BGA4E Board Gateway", version="2.0")

_lock = threading.Lock()
# seq 用毫秒时间戳做起点：网关重启后不会回退，否则显示板记住旧 seq 会永远认为“没变化”
_state = {"seq": int(time.time() * 1000), "payload": None, "tiles": [], "ts": 0.0}

# 按牌种缓存重识别结果，key=(seq, domain)，避免每次轮询都跑一遍模型
_DOMAIN_CACHE = {}


# --------------------------------------------------------------------------
# 回包压缩：先给全，超了按 text → low → domain → 截断牌名 的顺序降级
# --------------------------------------------------------------------------

def _dumps(obj) -> str:
    return json.dumps(obj, ensure_ascii=False, separators=(",", ":"))


def _size(s: str) -> int:
    return len(s.encode("utf-8"))


def _cap_copies(tiles, cap=4):
    """帧级记牌器：同一种牌一帧里最多 cap 张。

    只用于“手牌区 / 弃牌区”单独识别的场景：实物每种牌只有 4 张，
    同一帧里超出的只会是重复框、跨区误检。按置信度保留前 cap 张。
    """
    if not tiles:
        return tiles
    names = [str(t.get("name", "")) for t in tiles]
    if all(names.count(n) <= cap for n in set(names)):
        return tiles
    keep = set()
    by_name = {}
    for i, n in enumerate(names):
        by_name.setdefault(n, []).append(i)
    for idxs in by_name.values():
        idxs.sort(key=lambda i: -float(tiles[i].get("conf", 1)))
        keep.update(idxs[:cap])
    dropped = [names[i] for i in range(len(tiles)) if i not in keep]
    print("[board] 记牌器：丢弃超量牌 %s" % ",".join(dropped), flush=True)
    return [t for i, t in enumerate(tiles) if i in keep]


def compact(tiles, domain: str, ms: int, ok: int = 1, err: str = None,
            seq: int = 0, rid: str = None) -> str:
    names = [str(t.get("name", "?")) for t in tiles]
    low = [i for i, t in enumerate(tiles) if float(t.get("conf", 1)) < LOW_CONF]

    body = {"ok": ok, "n": len(names), "seq": seq, "ms": ms, "tiles": names}
    if rid:
        body["request_id"] = str(rid)[:32]
    if domain:
        body["domain"] = domain
    if low:
        body["low"] = low
    if err:
        body["err"] = err
    if names:
        body["text"] = " ".join(names)

    drop_order = ["text", "low", "domain", "ms", "request_id"]
    s = _dumps(body)
    for key in drop_order:
        if _size(s) <= RESP_LIMIT:
            return s
        body.pop(key, None)
        s = _dumps(body)

    # 还是超（十三张中文牌名理论不会，但兜底）：逐张截断
    while body.get("tiles") and _size(s) > RESP_LIMIT:
        body["tiles"] = body["tiles"][:-1]
        s = _dumps(body)
    return s


def _reply(tiles, domain, ms, **kw) -> Response:
    """直接用字节返回，避免框架重新序列化导致长度漂移。"""
    s = compact(tiles, domain, ms, **kw)
    return Response(content=s.encode("utf-8"),
                    media_type="application/json; charset=utf-8")


# --------------------------------------------------------------------------
# 与显示板共享的完整结果
# --------------------------------------------------------------------------

def _publish(tiles, domain: str, ms: int) -> int:
    names = [str(t.get("name", "?")) for t in tiles]
    low = [i for i, t in enumerate(tiles) if float(t.get("conf", 1)) < LOW_CONF]
    payload = {
        "v": 1,
        "ok": True,
        "domain": domain,
        "count": len(names),
        "cards": names,
        "codes": names,          # 兼容 camera 板 net_display.c 的字段名
        "conf": [round(float(t.get("conf", 1)), 3) for t in tiles],
        "text": " ".join(names),
        "title": "识别结果",
        "tts": "，".join(names),
        "duration_ms": 8000,
        "low_conf_idx": low,
        "ts": int(time.time() * 1000),
        "latency_ms": ms,
        "ms": ms,                # 同上，net_display.c 读的是 ms
    }
    with _lock:
        _state["seq"] += 1
        payload["seq"] = _state["seq"]
        _state["payload"] = payload
        _state["tiles"] = tiles
        _state["ts"] = time.time()
        return payload["seq"]


# --------------------------------------------------------------------------
# 建议（可选，后端没起就不调）
# --------------------------------------------------------------------------

async def _advice_for(tiles):
    if not GAME_ID:
        return ""
    try:
        async with httpx.AsyncClient(timeout=3.0, trust_env=False) as c:
            r = await c.post(
                "%s/api/games/%s/vision-tiles" % (BACKEND, GAME_ID),
                json={"player": 0, "tiles": [t.get("name") for t in tiles]},
            )
        if r.status_code < 300:
            adv = r.json().get("advice") or {}
            return (adv.get("text") or adv.get("title") or "")[:60]
    except Exception:  # noqa: BLE001
        pass
    return ""


# --------------------------------------------------------------------------
# 请求解析
# --------------------------------------------------------------------------

async def _parse_request(request: Request):
    """返回 (jpg_bytes, want_domain, meta, err)"""
    ctype = request.headers.get("content-type", "")
    if "application/json" in ctype:
        try:
            data = await request.json()
        except Exception:  # noqa: BLE001
            return b"", "", {}, "bad json"
        if not isinstance(data, dict):
            return b"", "", {}, "bad json"
        b64 = data.get("img") or data.get("image") or ""
        want = str(data.get("domain") or "").strip().lower()
        meta = {k: data.get(k) for k in ("w", "h", "jpg_bytes", "ts", "request_id", "v") if k in data}
        if not isinstance(b64, str) or not b64:
            return b"", want, meta, "no img"
        try:
            raw = base64.b64decode(b64, validate=False)
        except Exception:  # noqa: BLE001
            return b"", want, meta, "bad b64"
        return raw, want, meta, None

    form = await request.form()
    f = form.get("image")
    if f is None:
        return b"", "", {}, "no img"
    return await f.read(), str(form.get("mode", "")).lower(), {}, None


# --------------------------------------------------------------------------
# 路由
# --------------------------------------------------------------------------

@app.get("/api/v1/health")
@app.get("/health")
async def health():
    return {"ok": True, "seq": _state["seq"], "vision": VISION,
            "game": GAME_ID or None, "resp_limit": RESP_LIMIT,
            "ts": int(time.time() * 1000)}


@app.post("/api/v1/recognize")
@app.post("/recognize")
async def recognize(request: Request):
    t0 = time.time()
    raw, want_domain, meta, err = await _parse_request(request)
    if err:
        return _reply([], want_domain, 0, ok=0, err=err)
    if not raw:
        return _reply([], want_domain, 0, ok=0, err="empty")
    if len(raw) > MAX_UPLOAD:
        return _reply([], want_domain, 0, ok=0,
                      err="too_large %dKB" % (len(raw) // 1024))

    try:
        (RUNTIME / "last_frame.jpg").write_bytes(raw)
    except OSError:
        pass
    _set_frame(raw)

    mode = want_domain if want_domain in ("mahjong", "poker") else "auto"
    try:
        async with httpx.AsyncClient(timeout=60.0, trust_env=False) as c:
            r = await c.post(
                "%s/recognize" % VISION,
                files={"image": ("frame.jpg", raw, "image/jpeg")},
                data={"mode": mode},
            )
        r.raise_for_status()
        rec = r.json()
    except Exception as e:  # noqa: BLE001
        ms = int((time.time() - t0) * 1000)
        return _reply([], want_domain, ms, ok=0, err="vision down")

    tiles = rec.get("tiles", []) or []
    domain = rec.get("domain") or (want_domain or "mahjong")

    if domain == "mahjong":
        kept = [t for t in tiles if str(t.get("name", "")) in MAHJONG_STD]
        if len(kept) != len(tiles):
            print("[board] 丢弃非标准牌 %d 张：%s" % (
                len(tiles) - len(kept),
                ",".join(str(t.get("name")) for t in tiles if t not in kept)), flush=True)
        tiles = kept
    else:
        # 扑克：每种牌只有 1 张，同名的都是误检
        tiles = _cap_copies(tiles, 1)
    ms = int((time.time() - t0) * 1000)

    seq = _publish(tiles, domain, ms)
    try:
        (RUNTIME / "last_result.json").write_text(
            json.dumps({"seq": seq, "meta": meta, "domain": domain,
                        "tiles": tiles, "elapsed_ms": ms},
                       ensure_ascii=False, indent=2), encoding="utf-8")
    except OSError:
        pass

    if meta.get("request_id"):
        (RUNTIME / "last_request_id.txt").write_text(str(meta["request_id"]), encoding="utf-8")

    print("[board] seq=%d %d 张 %s %dms jpeg=%dB"
          % (seq, len(tiles), domain, ms, len(raw)), flush=True)
    return _reply(tiles, domain, ms, seq=seq, rid=meta.get("request_id"))


@app.get("/api/v1/latest")
@app.get("/api/v1/display/latest")
@app.get("/api/v1/last")
@app.get("/latest")
async def latest(since: int = -1, domain: str = "", region: str = "",
                 expect: int = 0, pick: str = "", exclude: str = "",
                 min_conf: float = 0.0, wait: int = 0):
    """domain=mahjong|poker 时，按该牌种重新识别最后一帧（避免扑克读到麻将牌）。

    pick=largest  按检测框面积从大到小排序（“读画面里最大的一张”）
    exclude=...   逗号分隔的牌名，先排除掉再返回（一般传当前手牌，
                  否则“读最大一张”会把手里已有的牌读出来，报“已经有这张了”）
    min_conf=...  低于该置信度直接丢弃
    wait=ms       先等一帧更新的画面再识别（用户刚把牌放到镜头前，旧帧里还没有）
    """
    want = (domain or "").strip().lower()
    if want not in ("mahjong", "poker"):
        want = ""
    excl_raw = _split_csv(exclude)
    need_custom = (bool(region and region not in ("", "all")) or expect > 0
                   or pick == "largest" or bool(excl_raw) or min_conf > 0)

    # 等一帧新画面：摄像头板每 0.5~2.4s 才传一帧，语音刚说完就识别很容易拿到旧帧
    if want and need_custom and wait > 0:
        seq0 = _FRAME["seq"]
        deadline = time.time() + min(float(wait), 3000.0) / 1000.0
        while _FRAME["seq"] == seq0 and time.time() < deadline:
            await asyncio.sleep(0.05)

    with _lock:
        payload = _state["payload"]
        seq = _state["seq"]
        tiles = _state["tiles"]
        frame = _FRAME.get("jpg") or b""

    if payload is None:
        return JSONResponse({"v": 1, "seq": 0, "ok": False, "err": "no result"},
                            media_type="application/json; charset=utf-8")

    # 请求的牌种不一致，或者指定了只读某区域/期望张数 -> 用最后一帧重跑
    # （之前只比 domain，导致 region=hand / expect=N 在日常情况（domain 已经对）下被完全忽略）
    if want and (payload.get("domain") != want or need_custom):
        key = (seq, want, region or "all", expect, pick, tuple(excl_raw), min_conf)
        cached = None if wait > 0 else _DOMAIN_CACHE.get(key)
        if cached is not None:
            return JSONResponse(cached, media_type="application/json; charset=utf-8")
        if not frame:
            return JSONResponse({"v": 1, "seq": seq, "ok": False, "domain": want,
                                 "err": "no frame"},
                                media_type="application/json; charset=utf-8")
        t0 = time.time()
        try:
            async with httpx.AsyncClient(timeout=60.0, trust_env=False) as c:
                r = await c.post("%s/recognize" % VISION,
                                 files={"image": ("frame.jpg", frame, "image/jpeg")},
                                 data={"mode": want, "region": region or "all",
                                       "expect": str(expect)})
            r.raise_for_status()
            rec = r.json()
        except Exception as e:  # noqa: BLE001
            return JSONResponse({"v": 1, "seq": seq, "ok": False, "domain": want,
                                 "err": "vision down"},
                                media_type="application/json; charset=utf-8")
        got = rec.get("tiles", []) or []
        if want == "mahjong":
            got = [t for t in got if str(t.get("name", "")) in MAHJONG_STD]
            # 只认手牌区/弃牌区时做帧级限数：同一张牌最多 4 张
            if region or expect > 0:
                got = _cap_copies(got, 4)
        else:
            got = _cap_copies(got, 1)
        seen = [str(t.get("name", "?")) for t in got]      # 过滤前：画面里检出的全部
        if excl_raw:
            if want == "poker":
                bad = {_poker_key(n) for n in excl_raw}
                got = [t for t in got if _poker_key(t.get("name", "")) not in bad]
            else:
                bad = set(excl_raw)
                got = [t for t in got if str(t.get("name", "")) not in bad]
        if min_conf > 0:
            got = [t for t in got if float(t.get("conf", 1)) >= min_conf]
        if pick == "largest":
            def _area(t):
                b = t.get("box") or [0, 0, 0, 0]
                return (b[2] - b[0]) * (b[3] - b[1])
            got = sorted(got, key=_area, reverse=True)
        ms = int((time.time() - t0) * 1000)
        names = [str(t.get("name", "?")) for t in got]
        tmp = {
            "v": 1, "ok": True, "domain": want, "count": len(names),
            "cards": names, "codes": names,
            "conf": [round(float(t.get("conf", 1)), 3) for t in got],
            "text": " ".join(names),
            "title": "识别结果", "duration_ms": 8000,
            "low_conf_idx": [i for i, t in enumerate(got)
                             if float(t.get("conf", 1)) < LOW_CONF],
            "ts": int(time.time() * 1000), "latency_ms": ms, "ms": ms,
            "seq": seq, "same": 0,
        }
        if excl_raw or min_conf > 0 or pick == "largest":
            tmp["seen"] = seen
            print("[board] 单张读牌 %s pick=%s 排除=%s min_conf=%.2f | 检出 %s | 返回 %s"
                  % (want, pick or "-", ",".join(excl_raw) or "-", min_conf,
                     ",".join(seen) or "-", ",".join(names) or "-"), flush=True)
        _DOMAIN_CACHE.clear()
        _DOMAIN_CACHE[key] = tmp
        print("[board] %s 重识别：%d 张" % (want, len(names)), flush=True)
        return JSONResponse(tmp, media_type="application/json; charset=utf-8")

    if since >= seq:
        return JSONResponse({"v": 1, "seq": seq, "same": 1},
                            media_type="application/json; charset=utf-8")
    return JSONResponse(payload, media_type="application/json; charset=utf-8")


@app.get("/api/v1/debug/last.jpg")
async def debug_frame():
    p = RUNTIME / "last_frame.jpg"
    if not p.exists():
        return JSONResponse({"ok": False, "err": "no frame"}, status_code=404)
    return Response(p.read_bytes(), media_type="image/jpeg")


@app.get("/api/v1/debug/last.json")
async def debug_result():
    p = RUNTIME / "last_result.json"
    if not p.exists():
        return JSONResponse({"ok": False, "err": "no result"}, status_code=404)
    return Response(p.read_bytes(), media_type="application/json")


# ---------------------------------------------------------------- 地址发现
# 板子不再写死电脑 IP：网关每秒广播自己的地址，板子收到后自动更新。
DISCOVERY_PORT = 47200
GW_PORT = int(os.environ.get("GW_PORT", "8010"))


def _local_ip() -> str:
    """取本机在热点网段里的地址（UDP connect 不发包，只用来选路由）。"""
    import socket as _s
    sk = _s.socket(_s.AF_INET, _s.SOCK_DGRAM)
    try:
        sk.connect(("8.8.8.8", 80))
        return sk.getsockname()[0]
    except Exception:
        return "127.0.0.1"
    finally:
        sk.close()


def _discovery_loop() -> None:
    import socket as _s, time as _t
    payload_ip = os.environ.get("BGA4E_ADVERTISE_IP", "").strip()  # 仅调试用
    sweep = 0
    while True:
        try:
            ip = payload_ip or _local_ip()
            msg = ("BGA4E|%s|%d" % (ip, GW_PORT)).encode("utf-8")
            sk = _s.socket(_s.AF_INET, _s.SOCK_DGRAM)
            sk.setsockopt(_s.SOL_SOCKET, _s.SO_BROADCAST, 1)
            # 1) 广播（路由器环境下通常有效）
            sk.sendto(msg, ("255.255.255.255", DISCOVERY_PORT))
            parts = ip.split(".")
            if len(parts) == 4:
                sk.sendto(msg, ("%s.%s.%s.255" % (parts[0], parts[1], parts[2]),
                                DISCOVERY_PORT))
            # 2) 本网段单播扫描（手机热点会丢广播，但单播能过）
            sweep += 1
            if sweep % 5 == 1 and len(parts) == 4:
                prefix = "%s.%s.%s." % (parts[0], parts[1], parts[2])
                for host in range(2, 255):
                    try:
                        sk.sendto(msg, (prefix + str(host), DISCOVERY_PORT))
                    except Exception:
                        pass
            sk.close()
        except Exception:
            pass
        _t.sleep(1.0)


def start_discovery() -> None:
    import threading as _th
    t = _th.Thread(target=_discovery_loop, daemon=True)
    t.start()
    print("[gateway] UDP 发现已启动，端口", DISCOVERY_PORT, flush=True)


start_discovery()


# ============================ 实时预览 ============================

@app.get("/api/v1/debug/stream")
async def debug_stream():
    """MJPEG 流：每收到新帧就推一次（浏览器里 <img> 直接能放）。"""
    def gen():
        last = -1
        while True:
            if _FRAME["seq"] != last and _FRAME["jpg"]:
                last = _FRAME["seq"]
                jpg = _FRAME["jpg"]
                yield (b"--frame\r\nContent-Type: image/jpeg\r\n"
                       b"Content-Length: " + str(len(jpg)).encode() + b"\r\n\r\n")
                yield jpg
                yield b"\r\n"
            else:
                time.sleep(0.05)
    return StreamingResponse(
        gen(), media_type="multipart/x-mixed-replace; boundary=frame",
        headers={"Cache-Control": "no-store", "X-Accel-Buffering": "no"})


_PREVIEW_HTML = """<!doctype html><html lang="zh"><head><meta charset="utf-8">
<title>BGA4E 摄像头预览</title>
<style>
 body{margin:0;background:#111;color:#eee;font-family:system-ui,"Microsoft YaHei",sans-serif}
 #wrap{position:relative;width:100vw;height:100vh;display:flex;align-items:center;justify-content:center}
 img{max-width:100%;max-height:100%;image-rendering:auto;background:#000}
 #zones{position:absolute;left:0;top:0;width:100%;height:100%;pointer-events:none;z-index:5}
 .hline{position:absolute;height:0;border-top:2px dashed #ffd166;box-shadow:0 0 6px #ffd16699}
 .hline span{position:absolute;left:8px;top:3px;font-size:14px;color:#ffd166;background:#000a;
            padding:2px 8px;border-radius:5px;white-space:nowrap}
 .hline.disc{border-top-color:#7ec8ff;box-shadow:0 0 6px #7ec8ff99}
 .hline.disc span{color:#7ec8ff}
 .band{position:absolute}
 #handband{background:rgba(255,209,102,.07);border-top:0}
 #hud{position:absolute;left:0;right:0;bottom:0;padding:10px 16px;background:linear-gradient(transparent,#000c);
      display:flex;gap:18px;align-items:center;font-size:18px}
 #codes{font-family:ui-monospace,Consolas,monospace;font-size:22px;letter-spacing:1px;color:#7ef}
 #meta{color:#9aa}
 #dot{width:10px;height:10px;border-radius:50%;background:#555}
 .on{background:#2ecc71 !important;box-shadow:0 0 8px #2ecc71}
 #top{position:absolute;top:8px;left:16px;font-size:14px;color:#aaa;background:#0008;padding:4px 10px;border-radius:6px}
</style></head><body>
<div id="wrap">
  <img id="v" src="/api/v1/debug/stream">
  <div id="zones">
    <div id="handband" class="band"></div>
    <div id="handline" class="hline"><span>参考线：已不限制区域，整幅画面里的牌都会识别</span></div>
  </div>
  <div id="top">整幅画面都会读牌（不限区域 __HAND_PCT__ 线）：牌平放、尽量靠近画面中间</div>
  <div id="hud"><div id="dot"></div><div id="codes">—</div><div id="meta"></div></div>
</div>
<script>
const img=document.getElementById('v'), codes=document.getElementById('codes'),
      meta=document.getElementById('meta'), dot=document.getElementById('dot');
const HAND_Y=__HAND_Y__;
let lastT=0, fps=0;
function layoutZones(){
  const r=img.getBoundingClientRect(), w=document.getElementById('wrap').getBoundingClientRect();
  const L=r.left-w.left, T=r.top-w.top, W=r.width, H=r.height;
  const hy=T+H*HAND_Y;
  const set=function(id,x,y,wd,ht){const e=document.getElementById(id);
    e.style.left=x+'px';e.style.top=y+'px';e.style.width=wd+'px';e.style.height=ht+'px';};
  set('handband',L,hy,W,H-(hy-T));
  set('handline',L,hy,W,0);
}
img.onerror=()=>{dot.classList.remove('on'); setTimeout(()=>{img.src='/api/v1/debug/stream?t='+Date.now()},1000);};
img.onload=()=>{dot.classList.add('on'); layoutZones();};
window.addEventListener('resize', layoutZones);
setInterval(layoutZones, 1000);
async function poll(){
  try{
    const r=await fetch('/api/v1/last',{cache:'no-store'}); const j=await r.json();
    const cs=(j.codes||[]);
    codes.textContent = cs.length? cs.join(' ') : '（未识别到牌）';
    meta.textContent = `n=${j.n??0}  ${j.ms??'-'}ms  ${j.age??''}`;
    dot.classList.add('on');
  }catch(e){ dot.classList.remove('on'); }
  setTimeout(poll, 800);
}
poll();
</script></body></html>"""


@app.get("/preview", response_class=HTMLResponse)
async def preview_page():
    html = (_PREVIEW_HTML
            .replace("__HAND_Y__", "%.4f" % HAND_Y)
            .replace("__HAND_PCT__", "%d%%" % round(HAND_Y * 100)))
    return HTMLResponse(html)
