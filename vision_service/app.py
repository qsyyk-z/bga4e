#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""vision_service/app.py —— BGA4E 识别服务（图片 → 牌名）

为什么单独一个进程：
    后端（FastAPI）只装了 fastapi/httpx，没有 torch/ultralytics；
    识别要用 GPU 和两套模型，所以拆成独立服务，后端通过 HTTP 调它。
    这样后端照样能在没有 GPU 的机器上跑。

接口：
    GET  /health                      → 模型是否就绪
    POST /recognize                   → 图片 → 牌名列表
         form: image (file), mode=auto|mahjong|poker, conf=0.25

启动（用带 torch 的环境）：
    D:\\训练\\venv\\Scripts\\python.exe -m uvicorn app:app --host 0.0.0.0 --port 8001
"""
import io
import os
import sys
import time
from pathlib import Path

import numpy as np
import torch
from fastapi import FastAPI, File, Form, HTTPException, UploadFile
from PIL import Image

# 复用主项目的识别代码
SCRIPTS = Path(r"D:\code\bga4e_ref\scripts")
sys.path.insert(0, str(SCRIPTS))
from cardtools import classify, crop_square, load_classifier, TF_VAL  # noqa: E402
from tile_segment import _candidates  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
MJ_MODELS = ROOT / "models"
DET2 = MJ_MODELS / "detector" / "best.pt"
POKER_W = Path(os.environ.get(
    "POKER_WEIGHTS", r"D:\训练\交接包\BGA4E_扑克识别\models\poker54\best.pt"))

app = FastAPI(title="BGA4E Vision Service", version="1.0")

_state = {}


def _load():
    """惰性加载模型（首次请求时）。"""
    if _state.get("ready"):
        return _state
    from ultralytics import YOLO

    det2 = YOLO(str(DET2))
    clf, names, mj_classes = load_classifier("mahjong", MJ_MODELS)
    # 标准麻将只有 34 种牌；分类器多了 8 张花牌（梅兰竹菊春夏秋冬），
    # 花牌永远不该出现在手牌里，识别成花牌都是误判。
    # 直接按 34 类重新取 argmax，而不是事后再把花牌丢掉 —— 那样会让张数少一张。
    mj_std_idx = [int(c["idx"]) for c in mj_classes if c.get("group") != "flower"]

    poker = None
    if POKER_W.exists():
        poker = YOLO(str(POKER_W))
    else:
        print(f"[warn] 扑克权重不存在：{POKER_W}")

    poker_clf, poker_clf_names = None, []
    try:
        poker_clf, poker_clf_names, _ = load_classifier("poker", MJ_MODELS)
        print(f"[vision] 扑克分类器：{len(poker_clf_names)} 类")
    except Exception as exc:      # noqa: BLE001
        print(f"[warn] 扑克分类器未加载：{exc}")

    _state.update({"ready": True, "det2": det2, "clf": clf, "mj_names": names,
                   "mj_std_idx": mj_std_idx,
                   "poker": poker,
                   "poker_names": poker.names if poker is not None else [],
                   "poker_clf": poker_clf, "poker_clf_names": poker_clf_names})
    print(f"[vision] 就绪：麻将 {len(names)} 类；扑克 "
          f"{len(_state['poker_names']) if poker else 0} 类")
    return _state


_SUIT_SYMBOLS = (("\u2660", "\u9ed1\u6843"), ("\u2665", "\u7ea2\u5fc3"),
                 ("\u2663", "\u6885\u82b1"), ("\u2666", "\u65b9\u7247"))


def _normalize_card_name(name):
    """把各种写法统一成屏板认识的格式：点数在前 + 中文花色。"""
    t = str(name).strip()
    for sym, cn in _SUIT_SYMBOLS:
        if sym in t:
            return t.replace(sym, "").strip() + cn
    t = (t.replace("\u7ea2\u6843", "\u7ea2\u5fc3")
          .replace("\u65b9\u5757", "\u65b9\u7247")
          .replace("\u8349\u82b1", "\u6885\u82b1")
          .replace(" ", ""))
    return t


# 区域划分（按画面高度归一化，可用环境变量调整）
#   手牌区：画面下方（离相机最近）；弃牌区：画面中部；其余一律忽略
_HAND_Y = float(os.environ.get("BGA4E_HAND_Y", "0.55"))
_DISCARD_Y0 = float(os.environ.get("BGA4E_DISCARD_Y0", "0.15"))


def _region_ok(box, img_h, region):
    if not region or region == "all":
        return True
    cy = (box[1] + box[3]) / 2.0 / max(1.0, float(img_h))
    if region == "hand":
        return cy >= _HAND_Y
    if region == "discard":
        return _DISCARD_Y0 <= cy < _HAND_Y
    return True


def _iou(a, b):
    ix1, iy1 = max(a[0], b[0]), max(a[1], b[1])
    ix2, iy2 = min(a[2], b[2]), min(a[3], b[3])
    inter = max(0.0, ix2 - ix1) * max(0.0, iy2 - iy1)
    ua = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - inter
    return inter / ua if ua > 0 else 0.0


def _order(tiles):
    """按行分组、行内从左到右（人读牌的顺序）。"""
    if not tiles:
        return tiles
    hs = [t["box"][3] - t["box"][1] for t in tiles]
    tol = 0.6 * float(np.median(hs))
    tiles = sorted(tiles, key=lambda t: (t["box"][1] + t["box"][3]) / 2)
    rows, cur = [], [tiles[0]]
    for t in tiles[1:]:
        if abs((t["box"][1] + t["box"][3]) / 2
               - (cur[-1]["box"][1] + cur[-1]["box"][3]) / 2) < tol:
            cur.append(t)
        else:
            rows.append(cur)
            cur = [t]
    rows.append(cur)
    out = []
    for r in rows:
        out.extend(sorted(r, key=lambda t: (t["box"][0] + t["box"][2]) / 2))
    return out


def _detect_domain(st, img_path, img_size, imgsz=1600):
    """用 2 类检测器判断这是麻将桌还是扑克桌。"""
    cands = _candidates(img_path, DET2, conf=0.05, imgsz=imgsz)
    n_mj = n_pk = 0
    det2_names = st["det2"].names          # {0: 'mahjong', 1: 'poker'} 之类
    # _candidates 不带类别，这里直接用 det2 跑一遍拿类别
    res = st["det2"].predict(str(img_path), imgsz=imgsz, conf=0.25, verbose=False)[0]
    for b in res.boxes:
        ci = int(b.cls.item())
        nm = str(det2_names.get(ci, ci)).lower()
        if "mahjong" in nm or "mj" in nm:
            n_mj += 1
        elif "poker" in nm or "pk" in nm:
            n_pk += 1
        else:
            n_pk += 1
    return ("mahjong" if n_mj >= n_pk else "poker"), n_mj, n_pk, len(cands)


def _box_area(b):
    return max(0.0, b[2] - b[0]) * max(0.0, b[3] - b[1])


@torch.no_grad()
def _classify_mj_std(clf, crop, std_idx):
    """只在 34 张标准牌里取 argmax（花牌类概率直接置 0）。"""
    prob = torch.softmax(clf(TF_VAL(crop).unsqueeze(0)), 1)[0]
    mask = torch.zeros_like(prob)
    mask[std_idx] = 1.0
    prob = prob * mask
    p, c = float(prob.max()), int(prob.argmax())
    return c, p


def _partition_layout(boxes, H):
    """按画面布局把牌框分成（手牌, 弃牌, split_y）。

    手牌：离相机近 → 框更大、更靠下；弃牌：上方、框更小。
    分不出来时退回“y 最大间隙”切分，再不行全算手牌。
    """
    if not boxes:
        return [], [], None
    if len(boxes) == 1:
        return list(boxes), [], None

    areas = sorted(_box_area(b) for b in boxes)
    med = areas[len(areas) // 2]
    ratio = float(os.environ.get("BGA4E_NEAR_RATIO", "1.15"))
    near = [b for b in boxes if _box_area(b) >= med * ratio]
    if 0 < len(near) < len(boxes):
        far = [b for b in boxes if b not in near]
        return near, far, None

    srt = sorted(boxes, key=lambda b: (b[1] + b[3]))
    cys = [((b[1] + b[3]) / 2.0) / float(H) for b in srt]
    gap, idx = -1.0, None
    for i in range(len(cys) - 1):
        d = cys[i + 1] - cys[i]
        if d > gap:
            gap, idx = d, i
    if idx is not None and gap >= float(os.environ.get("BGA4E_SPLIT_GAP", "0.05")):
        return srt[idx + 1:], srt[:idx + 1], (cys[idx] + cys[idx + 1]) / 2.0
    return list(boxes), [], None


def _recognize_mahjong(st, img, img_path, imgsz, pad, region="all", expect=0):
    """2 类检测器给框 → 逐框用 42 类分类器读牌名。"""
    img_size_h = img.size[1]
    res = st["det2"].predict(str(img_path), imgsz=imgsz, conf=0.15, verbose=False)[0]
    det_names = st["det2"].names
    boxes = []
    for b in res.boxes:
        ci = int(b.cls.item())
        nm = str(det_names.get(ci, ci)).lower()
        if "poker" in nm or "pk" in nm:
            continue
        x1, y1, x2, y2 = [float(v) for v in b.xyxy[0]]
        w, h = x2 - x1, y2 - y1
        if w < 8 or h < 8:
            continue
        boxes.append((x1, y1, x2, y2))
    # 去重（同一张牌可能多框）
    boxes.sort(key=lambda b: -(b[2] - b[0]) * (b[3] - b[1]))
    kept = []
    for b in boxes:
        if all(_iou(b, k) < 0.55 for k in kept):
            kept.append(b)

    zone = {}
    if region in ("hand", "discard"):
        # 先按 y 分带（手牌在下半部、弃牌在中部），再在带内限数。
        # 之前 expect>0 时直接拿“全图最大的 N 张”，手牌不够 N 张就会从弃牌区拉一张进来，
        # 或者把别家/牌墙里的牌当成手牌。
        band = [b for b in kept if _region_ok(b, img_size_h, region)]
        if expect > 0:
            band = sorted(band, key=lambda b: -_box_area(b))[:expect]
        kept = sorted(band, key=lambda b: (b[1] + b[3]))
        for b in kept:
            zone[b] = region
    elif region in ("band_hand", "band_discard"):
        want = "hand" if region == "band_hand" else "discard"
        kept = [b for b in kept if _region_ok(b, img_size_h, want)]
        for b in kept:
            zone[b] = want

    tiles = []
    for b in kept:
        idx, p = _classify_mj_std(st["clf"], crop_square(img, b, pad=pad), st["mj_std_idx"])
        tiles.append({"name": st["mj_names"][idx], "conf": round(float(p), 3),
                      "box": [round(float(v), 1) for v in b], "domain": "mahjong",
                      "zone": zone.get(b, "all")})
    return tiles


def _iou(a, b):
    ix1, iy1 = max(a[0], b[0]), max(a[1], b[1])
    ix2, iy2 = min(a[2], b[2]), min(a[3], b[3])
    inter = max(0.0, ix2 - ix1) * max(0.0, iy2 - iy1)
    ua = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - inter
    return inter / ua if ua > 0 else 0.0


def _recognize_poker(st, img_path, imgsz, conf, pad=0.06):
    """检测 -> 去重/过滤 -> 分类器复核牌名。

    之前直接把每个 YOLO 框当成一张牌，重复框和背景误检都会计入，
    所以张数会在 4/5/6/7 之间飘。
    """
    res = st["poker"].predict(str(img_path), imgsz=imgsz, conf=conf, verbose=False)[0]
    names = st["poker_names"]
    img = Image.open(img_path).convert("RGB")
    area_img = float(img.size[0] * img.size[1])

    cands = []
    for b in res.boxes:
        cands.append(([float(v) for v in b.xyxy[0]],
                      names[int(b.cls.item())], float(b.conf.item())))
    cands.sort(key=lambda t: -t[2])

    kept = []
    for bx, name, cf in cands:
        w, h = bx[2] - bx[0], bx[3] - bx[1]
        if w < 40 or h < 40:
            continue
        if not (0.005 < (w * h) / area_img < 0.25):
            continue
        if not (0.40 <= w / h <= 2.0):
            continue
        if any(_iou(bx, k[0]) > 0.40 for k in kept):
            continue
        if any(name == k[1] for k in kept):
            continue
        kept.append((bx, name, cf))

    clf = st.get("poker_clf")
    clf_names = st.get("poker_clf_names") or []
    tiles = []
    for bx, name, cf in kept:
        final_name, final_conf = name, cf
        if clf is not None and clf_names:
            try:
                idx, prob = classify(clf, crop_square(img, bx, pad=pad))
                if float(prob) >= 0.45:
                    final_name, final_conf = clf_names[idx], float(prob)
            except Exception:      # noqa: BLE001
                pass
        tiles.append({"name": _normalize_card_name(final_name), "conf": round(float(final_conf), 3),
                      "box": [round(float(v), 1) for v in bx],
                      "domain": "poker",
                      "det_name": name, "det_conf": round(float(cf), 3)})
    return tiles


@app.get("/health")
def health():
    try:
        st = _load()
        return {"ok": True, "mahjong_classes": len(st["mj_names"]),
                "poker_classes": len(st["poker_names"]),
                "poker_ready": st["poker"] is not None}
    except Exception as e:      # noqa: BLE001
        return {"ok": False, "error": str(e)}


@app.post("/recognize")
async def recognize(image: UploadFile = File(...),
                    mode: str = Form("auto"),
                    conf: float = Form(0.25),
                    pad: float = Form(0.10),
                    region: str = Form("all"),
                      expect: int = Form(0)):
    t0 = time.time()
    raw = await image.read()
    if not raw:
        raise HTTPException(status_code=400, detail="空图片")
    st = _load()

    tmp = Path(os.environ.get("TEMP", ".")) / f"bga4e_vision_{int(time.time()*1000)}.jpg"
    tmp.write_bytes(raw)
    try:
        img = Image.open(io.BytesIO(raw)).convert("RGB")
        img_size = img.size

        if mode == "auto":
            domain, n_mj, n_pk, n_cand = _detect_domain(st, tmp, img_size)
        else:
            domain, n_mj, n_pk, n_cand = mode, 0, 0, 0

        if domain == "mahjong":
            tiles = _recognize_mahjong(st, img, tmp, 1600, pad, region, expect)
        else:
            if st["poker"] is None:
                raise HTTPException(status_code=503, detail="扑克权重未加载")
            tiles = _recognize_poker(st, tmp, 960, conf)
    finally:
        try:
            tmp.unlink()
        except OSError:
            pass

    tiles = _order(tiles)
    return {"domain": domain, "region": region, "count": len(tiles),
            "tiles": tiles,
            "debug": {"det_mahjong": n_mj, "det_poker": n_pk, "candidates": n_cand},
            "elapsed_ms": round((time.time() - t0) * 1000, 1),
            "model": {"mahjong": "CardNet 42cls", "poker": "yolo54g 54cls"}}
