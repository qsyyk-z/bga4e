#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""static_check.py —— 不开服务、不加载模型的三种检查

1) 语法/导入检查（py_compile）
2) 路由表与字段静态扫描（AST，不执行）
3) compact() 纯函数单测（直接调用，不联网）

用法： D:\\训练\\venv\\Scripts\\python.exe static_check.py
"""
import ast
import json
import os
import py_compile
import re
import sys
import tempfile
from pathlib import Path

VS = Path(r"D:\code\bga4e_ref\vision_service")
GW = VS / "board_gateway.py"
APP = VS / "app.py"

rows = []


def check(name, ok, detail=""):
    rows.append((name, bool(ok), detail))
    print(("  [PASS] " if ok else "  [FAIL] ") + name + (("  " + detail) if detail else ""))
    return ok


def warn(name, detail):
    rows.append((name, None, detail))
    print("  [WARN] " + name + "  " + detail)


# ---------------------------------------------------------------- 1. 语法
def syntax():
    print("\n== 1. 语法/导入检查 ==")
    for p in (GW, APP):
        try:
            py_compile.compile(str(p), cfile=os.path.join(tempfile.gettempdir(), p.stem + ".pyc"),
                               doraise=True)
            check("编译通过 " + p.name, True)
        except Exception as e:  # noqa: BLE001
            check("编译通过 " + p.name, False, repr(e))


# ---------------------------------------------------------------- 2. AST 扫描
def routes():
    print("\n== 2. 路由与字段静态扫描 ==")
    src = GW.read_text(encoding="utf-8")
    tree = ast.parse(src)

    found = []
    for node in ast.walk(tree):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            for dec in node.decorator_list:
                if (isinstance(dec, ast.Call) and isinstance(dec.func, ast.Attribute)
                        and isinstance(dec.func.value, ast.Name) and dec.func.value.id == "app"):
                    if dec.args and isinstance(dec.args[0], ast.Constant):
                        found.append((dec.func.attr.upper(), dec.args[0].value, node.name))
    print("      发现路由：")
    for m, path, fn in found:
        print("        %-5s %-26s -> %s" % (m, path, fn))

    need = {
        "POST /api/v1/recognize": any(m == "POST" and p == "/api/v1/recognize" for m, p, _ in found),
        "GET  /api/v1/latest": any(m == "GET" and p == "/api/v1/latest" for m, p, _ in found),
        "GET  /api/v1/health": any(m == "GET" and p == "/api/v1/health" for m, p, _ in found),
        "GET  /api/v1/debug/last.jpg": any(m == "GET" and p == "/api/v1/debug/last.jpg" for m, p, _ in found),
    }
    for k, v in need.items():
        check("路由存在 " + k, v)

    check("保留旧路径 /recognize", any(p == "/recognize" for _, p, _ in found))
    check("保留旧路径 /latest", any(p == "/latest" for _, p, _ in found))

    # 关键常量
    check("RESP_LIMIT 已定义", "RESP_LIMIT" in src, "512")
    m = re.search(r"RESP_LIMIT\s*=\s*(\d+)", src)
    limit = int(m.group(1)) if m else 0
    check("回包上限 ≤500B（给固件留余量）", 0 < limit <= 500, "RESP_LIMIT=%d" % limit)
    check("带 seq 字段", '"seq"' in src or "'seq'" in src)
    check("带 low 阈值", "LOW_CONF" in src)
    check("上传大小上限", "MAX_UPLOAD" in src)


# ---------------------------------------------------------------- 3. compact 单测
def compact_tests():
    print("\n== 3. compact() 纯函数单测 ==")
    sys.path.insert(0, str(VS))
    import board_gateway as bg

    LIMIT = bg.RESP_LIMIT

    def ok_json(s):
        try:
            json.loads(s)
            return True
        except Exception:  # noqa: BLE001
            return False

    cases = [
        ("14 张中文牌名", [{"name": n, "conf": 0.9} for n in
                          ["1万", "2万", "3万", "4万", "5万", "6万", "7万", "8万", "9万",
                           "东", "南", "西", "北", "中"]], "mahjong"),
        ("13 张 + 低置信", [{"name": "五万", "conf": 0.3}] * 13, "mahjong"),
        ("空结果", [], "mahjong"),
        ("30 张（超量兜底）", [{"name": "九筒", "conf": 0.8}] * 30, "mahjong"),
        ("扑克 5 张", [{"name": n, "conf": 0.95} for n in ["A♠", "10♥", "K♦", "3♣", "2♠"]], "poker"),
        ("超长牌名", [{"name": "X" * 40, "conf": 0.9}] * 13, "mahjong"),
    ]
    for label, tiles, domain in cases:
        s = bg.compact(tiles, domain, 999, seq=7)
        n = len(s.encode("utf-8"))
        check("%s ≤%dB" % (label, LIMIT), n <= LIMIT, "%dB" % n)
        check("%s 是合法 JSON" % label, ok_json(s))

    # 错误路径
    e = bg.compact([], "", 0, ok=0, err="vision down")
    check("错误回包合法", ok_json(e) and json.loads(e)["ok"] == 0, e)

    # 字段完整性
    body = json.loads(bg.compact([{"name": "五万", "conf": 0.95}], "mahjong", 800, seq=3))
    check("含 ok/n/seq/ms/tiles", all(k in body for k in ("ok", "n", "seq", "ms", "tiles")), str(body))
    check("n 与 tiles 长度一致", body["n"] == len(body["tiles"]))

    # request_id 回显（契约要求）
    with_rid = json.loads(bg.compact([{"name": "五万", "conf": 0.9}], "mahjong", 1,
                                     seq=1, rid="c7a31f"))
    check("request_id 已回显", with_rid.get("request_id") == "c7a31f", str(with_rid))
    s_rid = bg.compact([{"name": n, "conf": 0.9} for n in ["1万"] * 14],
                       "mahjong", 500, seq=2, rid="c7a31f")
    check("带 request_id 仍 ≤%dB" % LIMIT, len(s_rid.encode()) <= LIMIT,
          "%dB" % len(s_rid.encode()))

    # JSONResponse 是否会改变字节数
    from fastapi.responses import JSONResponse
    s = bg.compact([{"name": n, "conf": 0.9} for n in ["1万"] * 14], "mahjong", 500, seq=2)
    rendered = JSONResponse(json.loads(s)).body
    check("JSONResponse 渲染后仍 ≤%dB" % LIMIT, len(rendered) <= LIMIT,
          "compact=%dB rendered=%dB" % (len(s.encode()), len(rendered)))


def main():
    syntax()
    routes()
    compact_tests()
    total = len([r for r in rows if r[1] is not None])
    passed = len([r for r in rows if r[1] is True])
    fails = [(n, d) for n, ok, d in rows if ok is False]
    warns = [(n, d) for n, ok, d in rows if ok is None]
    print("\n" + "=" * 62)
    print("通过 %d/%d，警告 %d" % (passed, total, len(warns)))
    for n, d in fails:
        print("  [FAIL] %s  %s" % (n, d))
    for n, d in warns:
        print("  [WARN] %s  %s" % (n, d))
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main())
