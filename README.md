# BGA4E · 桌面棋牌助手

> 摄像头认牌 + 本地规则引擎 + 语音陪练：给真实牌桌上的**麻将**和 **Cabo 扑克**做一位"电子牌童"。

把牌放到摄像头前，系统认出牌名、维护整局状态、算好该打哪张，再用语音告诉你；
4.3 寸触摸屏同步显示四家牌桌、弃牌河与建议。**不需要联网也能玩**（AI 陪玩模式）。

**硬件**：ESP32-S3 摄像头板 + ESP32-S3-Touch-LCD-4.3C + 一台电脑（识别与网关）。
**软件**：ESP-IDF 5.5.6 固件 + FastAPI 网关/视觉服务 + Ultralytics YOLOv8 / CardNet。

---

## 目录

- [0. 能力一览](#0-能力一览)
- [1. 5 分钟跑起来](#1-5-分钟跑起来)
- [2. 使用流程](#2-使用流程)
- [3. 系统架构](#3-系统架构)
- [4. 硬件](#4-硬件)
- [5. 软件结构](#5-软件结构)
- [6. 服务端接口](#6-服务端接口)
- [7. 识别模型与训练](#7-识别模型与训练)（数据 → 标注修复 → 训练 → 指标 → 导出的完整记录）
- [8. 规则引擎与语音助手](#8-规则引擎与语音助手)
- [9. 配置](#9-配置)
- [10. 构建与烧录](#10-构建与烧录)
- [11. 调试与排障](#11-调试与排障)
- [12. 测试与验证](#12-测试与验证)
- [13. 常见问题](#13-常见问题)
- [14. 许可与致谢](#14-许可与致谢)

---

原文保留说明：本文由两份文档合并而成——产品手册（能力、上手、架构、接口、排障）与 M08 报告版《麻将 / 扑克牌识别模型》（基于 `02_Face_recognition_project` 的 ESP-DL 推理框架，补齐「数据 → 标注修复 → 训练 → 量化/导出」整条链路）。原版的数据清洗、类别核对、训练与量化章节**一字未删**，全部收进第 7 章。

---

## 0. 能力一览

| 能力 | 说明 |
| --- | --- |
| 🀄 麻将 | 136 张（34 种 × 4），吃 / 碰 / 杠 / 胡；听牌、进张、向听数实时计算；吃只能吃上家 |
| 🃏 Cabo 扑克 | 54 张（含 2 张王），每人 5 张、牌墙 44；抽牌 / 拿弃牌 / 弃牌 / 喊 Cabo / 自动计分 |
| 👁 识别 | YOLOv8n 两段式：检测"牌在哪" → CardNet 分类"是什么牌" |
| 🗣 语音 | 小智 + 27 个 MCP 工具：说"我打红桃 3""对家喊 Cabo"都能落地 |
| 📺 触屏 | 4.3" 800×480：四家牌桌、弃牌河、手牌、建议面板、触控出牌 |
| 🔌 两种模式 | **AI 陪玩**（离线，板端引擎自己出牌）/ **真实牌桌**（摄像头读牌 + 语音记账） |
| 🧮 可解释 | 每条建议带"为什么"：向听、进张、危险度、对手画像、手牌路线 |

> 识别指标（见第 7 节）：同源测试集 97.5%，真实上手拍摄 88.7%，40% 遮挡时 69.5%。
> 我们不隐藏这些差距——**真实场景的数字才是产品数字**。

---

## 1. 5 分钟跑起来

### 1.1 你需要什么

| 角色 | 硬件 | 作用 |
| --- | --- | --- |
| 摄像头板 | ESP32-S3 + OV5640（USB 供电） | 每 2 秒拍一张 1600×1200 JPEG，POST 给网关 |
| 显示板 | ESP32-S3-Touch-LCD-4.3C（800×480） | 牌桌 UI、规则引擎、语音交互 |
| 电脑 | Windows + Python 3.11/3.12 | 网关（8010）+ 视觉服务（8001） |
| 网络 | 2.4G 热点（手机热点即可） | 三端在同一网段 |

> ⚠️ **必须是 2.4G 热点**：ESP32-S3 不支持 5GHz。手机热点默认一般是 2.4G，注意别锁 5G。

### 1.2 网络拓扑

```text
                手机热点（示例 192.168.43.0/24）
                             │
        ┌────────────────────┼────────────────────┐
        │                    │                    │
   电脑 192.168.43.5     摄像头板 .7          4.3C 显示板 .8
   ├─ :8010 网关        └─ 2s 一帧 JPEG       └─ 轮询网关 + 语音
   ├─ :8001 视觉服务
   └─ :8000 牌局后端（可选）
```

IP 是示例，实际以 `ipconfig` / 路由器后台为准；摄像头板里填的是**电脑的 IP**。

### 1.3 电脑端：启动网关与视觉服务

```powershell
cd vision_service
.\start_services.ps1          # 同时拉起 :8010 网关 + :8001 视觉
```

验证（浏览器或命令行）：

```powershell
curl.exe http://127.0.0.1:8010/api/v1/health
# {"ok":true,"seq":179682..., "ms":..., ...}
```

- `vision_service/` 是网关与识别服务：`board_gateway.py`（对板子的接口）、`app.py`（YOLO + CardNet）。
- 若你的克隆里没有 `vision_service/`，请从开发机复制过来（**不要带 `*.log` 和历史备份**）。

### 1.4 摄像头板：配置、编译、烧录

**（1）填私有配置**（WiFi 名/密码/电脑 IP 不入库）：

```powershell
cd firmware_app\main\APP
copy net_client_local.h.example net_client_local.h
notepad net_client_local.h
```

```c
#define BGA4E_WIFI_SSID   "你的 2.4G 热点名"
#define BGA4E_WIFI_PASS   "你的热点密码"
#define BGA4E_SERVER_URL  "http://192.168.43.5:8010/api/v1/recognize"
#define BGA4E_DISPLAY_URL "http://192.168.43.5:8010/api/v1/last"
```

**（2）编译**（独立 `build_net/` 目录，不动原 `build/`）：

```powershell
cd firmware_app
.\build_net.ps1 build
```

**（3）烧录**（COM 口用 `identify_ports.ps1` 找）：

```powershell
.\build_net.ps1 -p COM3 -b 460800 flash
# 等价：idf.py -B build_net -DSDKCONFIG=build_net/sdkconfig -p COM3 -b 460800 flash
```

第一次烧录、或改了分区表时，需要先 `erase_flash` 再 flash。

### 1.5 显示板 4.3C：编译、烧录

```powershell
cd xiaozhi
.\build_display.ps1        # 用 ESP-IDF 5.5.6 编译到 build_net/
```

烧录（COM4）：

```powershell
.\build_display.ps1 -p COM4 -b 460800 flash
# 或直接烧已生成的 bin：
# esptool --chip esp32s3 -p COM4 -b 460800 write_flash 0xd000 build_net/ota_data_initial.bin 0x100000 build_net/AiXiaoZhi_Hiwonder.bin
```

> 打开 COM4 会拉低 DTR/RTS 复位板子，属正常现象；不要一边读串口一边烧录。

### 1.6 验证整条链路

1. 浏览器打开 **`http://<电脑IP>:8010/preview`** → 应看到摄像头实时画面（含手牌区参考线）。
2. 4.3C 上点「读牌」→ 屏幕应显示读到的牌名。
3. 对小智说"给我建议" → 屏幕出现建议，语音播报。

---

### 1.7 单板识别固件：不联网直接烧录

仓库里的 `firmware_app/` 是完整 ESP-IDF 工程，模型 int8 系数已编进 `main/model/`：

```bash
git clone https://github.com/qsyyk-z/bga4e.git
cd bga4e/firmware_app
idf.py set-target esp32s3
idf.py build
idf.py -p COMx flash monitor
```

用法：把**一张牌放在画面中央**（距离 10–20 cm），屏幕显示识别结果；**短按 BOOT** 切换麻将/扑克，**长按 BOOT** 显示/隐藏置信度。

> 数据集图像不随仓库分发，`datasets/` 只保留 `meta/`；需要复现训练时按第 7.3、7.6 节脚本从原始 `扑克/麻将` 目录重建。

## 2. 使用流程

### 2.1 开机菜单

| 入口 | 说明 |
| --- | --- |
| **开始牌局** | 选麻将 / 扑克 → 选座位 → 读入手牌（相机 / SD / 语音） |
| **AI 陪玩** | 跳过读手牌，板端引擎自动发牌；三家自动摸打，轮到你时停住 |
| **语音** | 回到小智对话；可切"一直听 / 按键说" |

### 2.2 麻将

1. **读入手牌**：点「读牌」读摄像头，或点「SD读牌」读 `/sdcard/bga4e/cards.json`，或说"我的手牌是…"。
2. **出牌**：手牌可直接点；或说"我打 3 条"。
3. **吃碰杠胡**：轮到时可点按钮，或说"我碰"/"我吃 3 条"/"我胡了"。
4. **建议**：点「建议」→ 本地规则引擎立即给出（向听 / 进张 / 危险度），LLM 组织成一句人话。

> 花牌（梅兰竹菊春夏秋冬）会被主动丢弃，不计入胡牌。

### 2.3 Cabo 扑克

一局流程：**抽（牌墙或弃牌堆顶）→ 弃一张 → 轮到对家**；有人喊 Cabo 后，对方再走一回合即亮牌。

- 抽：点「读牌」读新摸的牌；说"我拿弃牌堆顶的红桃 3"也可以
- 弃：直接点手牌，或说"我打梅花 5"
- Cabo：说"我喊 Cabo" / "对家喊 Cabo"
- 亮牌：按提示报双方各 5 张，机器比较牌型并计分

计分：喊 Cabo 者赢 **+2**，输则对方 +2；没人喊时赢家 **+1**；先到 **10** 分获胜。

### 2.4 语音指令表

按功能分组，工具名即 MCP 接口名：

| 场景 | 说 | 工具 |
| --- | --- | --- |
| 看牌局 | "现在什么情况" | `self.mahjong.get_state` |
| 要建议 | "给我建议" | `self.mahjong.get_advice` |
| 读一张牌 | "读最大的牌""读一下这张" | `self.draw_camera` |
| 纠错 | "这张是梅花 3，不是黑桃 3" | `self.correct_card` |
| 报手牌 | "我的手牌是一万、二万…" | `self.mahjong.set_hand` / `self.poker.set_hand` |
| 出牌 | "我打 3 条""我打红桃 3" | `self.mahjong.voice_discard` / `self.poker.discard_card` |
| 吃碰杠 | "我碰""我吃 4 条""我杠" | `self.mahjong.claim` / `self.mahjong.voice_meld` |
| 胡 | "我胡了" | `self.mahjong.voice_win` |
| 摸牌 | "该我摸牌了" | `self.mahjong.draw_tile` / `self.poker.report_event` |
| 扑克对家动作 | "对家盲摸""对家拿了弃牌堆顶" | `self.poker.opp_draw` |
| 扑克 Cabo | "对家喊 Cabo" | `self.poker.opp_cabo` |
| 亮牌 | "我的是…对家是…" | `self.poker.showdown` |
| 下一轮 | "下一轮" | `self.poker.report_event` |

### 2.5 读牌与"撞车"确认

桌面上五张手牌都在画面里，所以"最大的那张"经常是**手里已有的牌**。系统按这个顺序处理：

1. 先**排除手里已有的牌**，取剩下最大的一张；
2. 如果一张都不剩（画面里只有已有的牌）→ 语音追问"你摸到的是哪张？直接说牌名"；
3. 你说"梅花 3" → 固件从语音文本里直接认出牌名落库（不依赖大模型是否调用工具）。

### 2.6 建议面板

点「建议」后，屏幕分三行显示：

- **动作**：打哪张（如"打 3 万"）
- **原因**：为什么（"3 万只剩 1 张，对家要万子"）
- **元信息**：向听 / 进张数 / 危险度来源（现物、同色副露、未见过）

LLM 不可用时（断网 / 超时），自动回退到**本地规则引擎**的建议，不会卡住。

---

### 2.7 4.3C 离线牌局怎么用（原版）

开机直接进入牌局菜单：

1. **开始牌局**：选择麻将/扑克、东/南/西/北座位；麻将下一步提示读入手牌。可以点“SD读牌”从 TF 卡读取 `/sdcard/bga4e/cards.json`，也可以点“语音”让小智调用 `set_hand` 录入；录入 13/14 张后自动进入牌局。扑克直接进入。
2. **生成演示牌局**：跳过读手牌，自动生成四家手牌；三家自动摸打，**轮到你时停住**，点手牌即可打出。演示中对手的吃/碰会自动记录，玩家自己的吃/碰用“语音”或 MCP 完成。
3. 牌局页显示当前玩家、牌墙、四家最近 10 张弃牌（固定方格）、吃碰副露和我的手牌；点“理牌”重新排序，点“建议”显示向听/进张计算后的推荐牌。
4. 点屏幕上的“语音”回到小智对话；4.3C 的 BOOT 键与 RGB 屏的数据脚 GPIO0 复用，不能当功能键，只能用触摸。小智通过本地 MCP 工具 `get_state/get_advice/set_hand/record_discard/discard_tile/claim/sort_hand` 读写同一局牌，不再访问 PC 后端。

> 4.3C 本身没有 DVP 摄像头接口。TF 卡路径是 `/sdcard/bga4e/cards.json`，格式支持数组、`{"hand":[...]}`、`{"cards":[...]}` 或单张对象；`backend/tools/camera_json_bridge.py` 可把摄像头串口输出的 JSON 存成每局一个 jsonl 和 `latest.json`。摄像头板没有 SD 卡槽，所以“摄像头模块自己每局写文件”仍需 SD 或额外存储；当前最稳的是把文件复制到 4.3C 的 TF 卡再点“SD读牌”。

### 2.8 摄像头 USB 实时预览（不开热点）

OV5640 画面走 USB 串口，由电脑本地网页显示，和烧录共用一个 COM 口：

```powershell
cd D:\M08\bga4e
.\firmware_app\run_camera_viewer.ps1
```

浏览器打开 <http://127.0.0.1:8080/>。0.5 版本**不再启动** `BGA4E-CAM` 热点；旧的 `docs/camera-web.md` 仅作历史记录，当前用法见 `docs/camera-usb-view.md`。

---

## 3. 系统架构

### 3.1 三端职责

| 端 | 职责 | 不做什么 |
| --- | --- | --- |
| 摄像头板 | 拍照 → JPEG 编码 → POST | 不做识别（省电、省内存、不抢 WiFi） |
| 电脑 | 网关路由、YOLO 检测、CardNet 分类 | 不做界面 |
| 4.3C 显示板 | 渲染、触控、规则引擎、语音工具 | 不做识别（算力不够） |

### 3.2 一次读牌的完整链路

```text
[4.3C] 点"读牌"
   │ GET /api/v1/display/latest?domain=poker&pick=largest&exclude=3黑,4红&wait=1500
   ▼
[网关 :8010]  等一帧更新的画面（wait）→ 取最近 JPEG
   │ POST /api/v1/recognize (JPEG)
   ▼
[视觉 :8001]  YOLOv8n 检测 → 逐框 CardNet 分类 → { tiles: [...] }
   │ JSON
   ▼
[网关]  归一化牌名 → 排除 exclude → 按面积排序 → 取最大
   │ JSON
   ▼
[4.3C]  PokerDrawCard → 落库 → 屏幕提示"已记下你摸到 红桃 5"
```

### 3.3 为什么识别放电脑

YOLOv8n 在 640×640 的算力，比 96×96 的 CardNet 高两个数量级；ESP32-S3 在同时跑 LVGL 和语音时扛不住。
把检测/分类放电脑的收益：

- 模型可以随时换，不用重烧板子
- 板子只解析 JSON，稳定、省电
- 多板子可以共用一个网关

代价：真实牌桌模式必须开着电脑和热点（离线 AI 陪玩模式不需要）。

### 3.4 端口一览

| 端口 | 服务 | 使用方 |
| --- | --- | --- |
| **8010** | 网关（`vision_service/board_gateway.py`） | 摄像头板上报、4.3C 轮询、浏览器预览 |
| **8001** | 视觉服务（`vision_service/app.py`） | 仅网关内部调用 |
| 8000 | 牌局后端（可选，麻将 Web 端） | 浏览器 |
| 8080 | USB 串口预览（可选） | 浏览器 |

---

### 3.5 与 02_Face_recognition_project 的关系

`02_Face_recognition_project` 是一个 **ESP-IDF + ESP-DL 的推理工程**，本身不包含训练代码。它提供的是：

| 02 中的模块 | 本项目的用法 |
| --- | --- |
| `main/APP/esp_face_recognition.cpp`：摄像头采集任务、AI 处理任务、队列/互斥锁、按键状态机 | 端侧流水线结构完全复用：摄像头 → 检测 → 裁剪 → 分类 → LCD 绘制 |
| `components/esp-dl`：`dl_image.hpp`、`dl_layer_*`、`dl_layer_model.hpp` | 分类器的算子只使用 ESP-DL 原生支持的 Conv2D / DepthwiseConv2D / ReLU / GlobalAvgPool / FC |
| `components/esp-dl/tools/quantization_tool` + `convert_tool` | 模型量化、系数导出、`config.json` 规范直接沿用（见第 7 节） |
| `components/modules/ai/who_ai_utils.cpp`、`fb_gfx.c` | 画框、写字的显示函数可直接复用 |
| `partitions-16MiB.csv` | 模型/数据分区布局可沿用 |

> 02 的人脸流水线是「检测 → 关键点 → 对齐 → 特征 → 匹配」；本项目的牌流水线是「检测 → 裁剪 → 分类」。两者在任务调度、内存管理、显示层上结构一致，区别只在中间的模型。

---

## 4. 硬件

### 4.1 显示板：ESP32-S3-Touch-LCD-4.3C

| 项 | 参数 |
| --- | --- |
| 主控 | ESP32-S3，16MB Flash，8MB PSRAM（Octal） |
| 屏幕 | 4.3" RGB LCD，800×480，16 位色 |
| 触摸 | GT911 电容触摸（I2C） |
| IO 扩展 | CH32V003（背光、按键、音频使能等） |
| 音频 | ES8311 编解码 + ES7210 双麦 ADC |
| 存储 | TF 卡（`/sdcard`） |
| 固件 | 双 OTA 分区（各 ~4MB），当前固件 4.03MB，余量约 44% |

> 屏幕是 RGB 直连（无控制器），**不支持硬件镜像**，所以 180° 旋转在软件层做（`lv_display_set_rotation` + 双缓冲）。

### 4.2 摄像头板

| 项 | 参数 |
| --- | --- |
| 主控 | ESP32-S3 + OV5640 |
| 输出 | 硬件 JPEG，**1600×1200（UXGA）**，quality 12 |
| 帧缓冲 | `fb_count = 2`（连续模式），PSRAM |
| SCCB | I2C（自动选口，与板载 IO 扩展不冲突） |
| 网络 | 2.4GHz WiFi，STA 模式（可选 APSTA 保留 `BGA4E-CAM` 网页） |
| 上报 | 每 2 秒 POST 一帧到网关 |

### 4.3 组网

- 手机热点（2.4G）最简单；家里路由器也可以
- 三端 IP 由 DHCP 分配，摄像头板需要**电脑的 IP**（写进 `net_client_local.h`）
- 热点重启后电脑 IP 可能变化，记得同步改配置

### 4.4 已知限制

- **不支持 5GHz**；5G 热点会连不上
- 摄像头板内部 SRAM 紧张：大缓冲必须放 PSRAM，否则 DMA 分配失败
- 4.3C 没有 DVP 摄像头接口，识别必须依赖摄像头板
- 摄像头板没有 SD 卡槽，牌局文件走 4.3C 的 TF 卡

---

## 5. 软件结构

```text
bga4e/
├── vision_service/          # 网关 + 视觉服务（FastAPI）
│   ├── board_gateway.py     # 对板子的 HTTP 接口、帧缓存、区域/排除/等新帧
│   ├── app.py               # YOLOv8n 检测 + CardNet 分类
│   └── start_services.ps1   # 一键拉起 :8010 + :8001
├── backend/                 # 可选：麻将牌局 Web 后端（FastAPI + SQLite + LLM）
├── firmware_app/            # 摄像头板 ESP-IDF 工程
│   ├── main/APP/net_client.c        # WiFi + 2s 上报
│   ├── main/APP/net_display.c       # 结果回显
│   ├── components/BSP/CAMERA/       # OV5640 驱动
│   └── build_net.ps1                # 独立构建目录
├── xiaozhi/                 # 4.3C 显示端 ESP-IDF 工程（小智 + LVGL）
│   ├── main/boards/common/local_game.cc   # 规则引擎（麻将 + Cabo）
│   ├── main/boards/common/mahjong_ui.cc   # LVGL 牌桌
│   ├── main/boards/common/mahjong_mcp.cc  # 语音工具（MCP）
│   ├── main/boards/common/camera_cards.cc # 读牌 HTTP 客户端
│   └── main/boards/common/wifi_board.cc   # WiFi + DNS 兜底
├── scripts/                 # 数据处理 / 训练 / 评估 / 量化（10–21 号）
├── models/                  # 检测器 + 分类器权重
├── datasets/                # 只保留 meta（原图不入库）
└── docs/                    # 补充说明
```

关键文件一览：

| 文件 | 作用 |
| --- | --- |
| `local_game.cc/h` | 牌局状态机 + 规则引擎（吃碰杠胡、Cabo 计分、建议计算） |
| `mahjong_ui.cc/h` | LVGL 界面：四家牌桌、手牌、弃牌河、建议面板 |
| `mahjong_mcp.cc` | 27 个语音工具的实现与描述（描述即 prompt） |
| `camera_cards.cc/h` | 读牌客户端：区域、张数、最大一张、排除手牌、等新帧 |
| `wifi_board.cc` | 连接后强制写公共 DNS，避免"能 ping 不能解析" |
| `net_client.c/h` | 摄像头板：STA 连接 + JPEG 上报 + 重试 |
| `board_gateway.py` | 网关：帧缓存、按牌种重识别、排除/排序/等待新帧 |
| `app.py` | 视觉：检测 → 裁剪 → 分类 → 归一化 |

---

### 5.1 单仓库目录（原版：重构后）

显示固件已经从小智上游工程收进本仓库，不再依赖外部 `AiXiaoZhi_Hiwonder_Sensor` 才能编译：

```text
bga4e/
├── backend/          # FastAPI + SQLite + serial_game_bridge.py
├── firmware_app/     # 摄像头 ESP-IDF 工程
├── xiaozhi/          # 小智 + 4.3C LVGL 显示 ESP-IDF 工程
├── scripts/          # 一键运行/烧录脚本
├── datasets/         # 数据 meta
├── models/           # 模型
└── docs/             # 说明
```

4.3C 显示板已经改成**离线牌局**，烧录后不需要 PC 后端，也不需要 WiFi：

```powershell
# 烧录 4.3C 显示板
.\scripts\flash_display.ps1 -Port COM9
```

后端和摄像头仍然保留，但只作为可选模块：

```powershell
# 可选：PC 端牌局后端
.\scripts\run_backend.ps1

# 可选：摄像头板
.\scripts\flash_camera.ps1 -Port COM8
```

说明：

- `xiaozhi/managed_components/`、`xiaozhi/build/` 只保留在本地，不入库；
- 首次编译会自动使用 `dependencies.lock` 里的版本；
- 旧的 `AiXiaoZhi_Hiwonder_Sensor` 和两个 bga4e clone 只作为备份，不再作为主工程。

### 5.2 目录结构（原版 M08 报告版）

```
bga4e/
├── README.md                      # 本文件
├── requirements.txt
├── datasets/
│   ├── meta/
│   │   ├── class_maps.json        # 42+52 类定义、扑克源类别重映射表
│   │   ├── annotations_clean.json# 清洗后的逐图标注（供训练/评估复用）
│   │   └── clean_report.json      # 清洗统计
│   ├── det/                       # 2 类检测数据集（YOLO 格式）
│   │   ├── images/{train,valid,test}/
│   │   ├── labels/{train,valid,test}/
│   │   └── data.yaml
│   └── cls/                       # 分类裁剪图（112×112）
│       ├── mahjong/{train,valid,test}/00..41/
│       └── poker/{train,valid,test}/00..51/
├── scripts/
│   ├── 00_check_env.py
│   ├── 01_inspect_data.py         # 原始数据体检 + 可视化
│   ├── 10_prepare_dataset.py      # 清洗、扑克重映射、生成检测/分类数据
│   ├── 12_train_detector.py       # YOLOv8n 2 类检测器
│   ├── 13_train_classifier.py     # 麻将/扑克分类器
│   ├── 14_autolabel.py            # 模型辅助补标注
│   ├── 15_eval_pipeline.py        # 检测+分类端到端评估
│   ├── 16_quantize_onnx.py        # ONNX int8 量化（PC 验证）
│   ├── 17_predict_image.py        # 单图检测+分类 demo
│   ├── 18_summary.py              # 汇总指标
│   ├── 19_eval_export.py          # 从 checkpoint 评估/导出
│   ├── 20_export_espdl_package.py # 打部署包
│   ├── 21_quantize_espdl.py       # ESP-DL 官方量化（Python 3.7）
│   ├── cardnet.py                 # 分类网络定义
│   ├── cardtools.py               # 推理/评估共用函数
│   └── run_all.ps1                # 一键流程
├── datasets/meta/                 # 类别映射、清洗标注（det/cls 图像不入库，脚本重建）
├── backend/                       # 牌局记录 / 展示 / 复盘 / LLM 策略后端
│   ├── README.md                  # 启动、API、识别接入、LLM 配置
│   ├── app/                       # FastAPI + SQLite + 麻将状态机 + 向听/LLM
│   ├── static/                    # 无构建依赖的网页牌桌
│   ├── tools/serial_bridge.py     # ESP32 串口识别结果 -> 后端
│   └── tests/                     # pytest（15 项）
├── xiaozhi/                       # 小智 ESP32 MCP + 4.3C LVGL 界面
│   ├── README.md                  # 拷贝、Kconfig、分区表、编译步骤
│   ├── main/boards/common/        # mahjong_mcp.cc / mahjong_ui.cc
│   ├── main/boards/waveshare-s3-touch-lcd-4.3c/
│   └── components/custom_io_expander_ch32v003/
├── firmware_app/                  # 完整 ESP-IDF 工程（可直接 idf.py build/flash）
│   ├── README.md                  # 烧录/按键/标签说明
│   ├── main/APP/esp_card_recognition.cpp
│   ├── main/model/                # 两份 int8 系数 + ESP-DL C++ 模型
│   └── components/                # BSP、摄像头、LCD、ESP-DL（来自 02 工程）
├── firmware/
│   ├── README.md                  # 部署包说明
│   ├── mahjong/                   # ONNX、int8、ESP-DL 系数、C++ 模型
│   └── poker/
├── models/
│   ├── pretrained/yolov8n.pt
│   ├── detector/                  # best.pt / best_320.onnx / best_640.onnx / metrics.json
│   │   └── auto/                  # 补标微调版（对比用，未作为最终模型）
│   ├── classifier_mahjong/        # best.pt / classifier.onnx / classifier_int8.onnx / classes.json / metrics.json
│   └── classifier_poker/
├── runs/                          # 训练日志、曲线、混淆矩阵
└── report/
    ├── 训练报告.md
    ├── metrics_summary.md
    ├── audit_raw.json
    ├── autolabel.json             # 自动补标清单（825 个新框）
    ├── mahjong_class_sheets/      # 42 类人工核对图
    ├── poker_class_sheets/        # 扑克类别核对图
    ├── det/                       # 检测器曲线/混淆矩阵
    └── pipeline_metrics.json
```

---

## 6. 服务端接口

### 6.1 `POST /api/v1/recognize`

摄像头板上报一帧（`multipart/form-data`：`image` 文件 + 可选 `domain`）。

| 字段 | 说明 |
| --- | --- |
| `image` | JPEG 二进制 |
| `domain` | `mahjong`（默认）/ `poker` |

返回：

```json
{"ok":true,"count":5,"codes":["3万","4万",...],"tiles":[{"name":"3万","conf":0.87,"box":[x1,y1,x2,y2]}],"ms":412}
```

### 6.2 `GET /api/v1/display/latest`

4.3C 轮询用。所有参数都可选：

| 参数 | 说明 |
| --- | --- |
| `since` | 上次的 `seq`；不传或 0 = 要最新一帧 |
| `domain` | `mahjong` / `poker`；与上报牌种不一致时会**按该牌种重识别** |
| `region` | `hand` / `discard` / `all`（默认 all） |
| `expect` | 期望张数（配合 region 使用） |
| `pick` | `largest`：按检测框面积从大到小排序 |
| `exclude` | 逗号分隔的牌名；按"点数+花色"归一化后排除（通常传当前手牌） |
| `min_conf` | 低于该置信度的候选直接丢弃 |
| `wait` | 毫秒；先等一帧更新的画面再识别（默认 0） |

返回：`{ok, seq, count, codes, cards, tiles, seen, same, ms}`

> `seen` 是过滤前的全部检出牌名，用于给小智解释"画面里只看到你已有的 3 黑、4 红"。

### 6.3 其它接口

| 接口 | 用途 |
| --- | --- |
| `GET /api/v1/last` | 最近一次结果（JSON） |
| `GET /api/v1/health` | 健康检查（seq、帧数、耗时） |
| `GET /preview` | 网页预览：MJPEG + 手牌区参考线 |
| `GET /api/v1/debug/last.jpg` | 最近一帧原图 |
| `GET /api/v1/debug/last.json` | 最近一次识别原始结果 |
| `GET /api/v1/debug/stream` | MJPEG 流 |

---

## 7. 识别模型与训练

### 7.1 两段式流水线

```text
整帧图像
  │
  ├─ YOLOv8n（2 类：麻将牌 / 扑克牌）→ 一张张牌的框
  │
  ├─ 按框裁剪（10% padding → 112×112 灰底方形）
  │
  └─ CardNet（麻将 42 类含花 / 扑克 54 类含王）→ 牌名
```

为什么不做端到端 54 类：类别长尾、花牌/王需要特殊处理、量化部署对算子有限制，两段式可以分别迭代、分别评估。

### 7.2 一句话总结（原版）

用公开的扑克 / 麻将检测数据集训练了一套 **两级识别流水线**：

```
摄像头图像
   │
   ├─ ① 检测器（YOLOv8n，2 类：麻将牌 / 扑克牌）→ 牌的位置
   │
   ├─ ② 按检测框裁剪 → 分类器（麻将 42 类 / 扑克 52 类）
   │
   └─ ③ 输出「3万」「A♠」等具体牌名
```

检测器与分类器均在 PC 上训练完成，可导出 ONNX / int8，并按 `02_Face_recognition_project` 中 ESP-DL 的方式迁移到 ESP32-S3。

### 7.3 数据来源与标注修复（原版，本项目的主要工作之一）

#### 7.3.1 原始数据

| 数据集 | 位置 | 图片 | 原始框 | 类别 | 标注格式 |
| --- | --- | ---: | ---: | ---: | --- |
| 扑克（Roboflow 100） | `扑克/poker_yolo_real` | 1,285 | 5,574 | 53（含脏类 `59`） | YOLO txt |
| 麻将（真实拍摄） | `麻将/mahjong_yolo_real` | 3,713 | 53,687 | 42，**无 data.yaml** | YOLO txt |

原始数据没有「缺标签文件 / 空标签文件」；问题集中在 **类别体系** 与 **框的质量**：

#### 7.3.2 发现的问题

1. **麻将没有类别名**：42 个类别号没有任何映射，无法训练分类器。
2. **麻将存在整排 / 多张牌粘连的大框**：4,032 个框面积超过 5%（例如一整排 14 张牌被标成 1 个框），会严重干扰检测。
3. **麻将长宽比异常框**：1,926 个框的宽高比不在 [0.22, 1.55]，多为横向长条/漏标。
4. **重复框**：37 个完全重复的框；极小框 12 个。
5. **扑克类别索引整体错位**：YOLO 导出的类别 0–18 实际是「下一张牌」，例如 `0=10♥`、`1=10♠`、`2=10♣`、`3=2♦`……，而 `20`（脏类 `59`）里放的其实是 `10♦`。直接按 `data.yaml` 训练会把牌名整体学错。
6. **扑克的 1 个噪声框**：源类别 `19` 只有 1 个框，内容是一张 J♦，属于错标。

> 这些问题不是靠「多训几个 epoch」能解决的，必须先修数据。

#### 7.3.3 麻将类别号 → 牌名（人工逐类核对）

原始数据没有类别名。做法是：对每个类别采样 4–8 张裁剪图，拼成 contact sheet，逐类目视确认（见 `report/mahjong_class_sheets/big_*.png`、`zoom_flowers_honors.png`）。最终映射：

| 类别号 | 牌名 | 类别号 | 牌名 | 类别号 | 牌名 |
| ---: | --- | ---: | --- | ---: | --- |
| 0 | 1条 | 15 | 4条 | 30 | 8万 |
| 1 | 1万 | 16 | 4万 | 31 | 8筒 |
| 2 | 1筒 | 17 | 4筒 | 32 | 9条 |
| 3 | 梅 | 18 | 竹 | 33 | 9万 |
| 4 | 春 | 19 | 冬 | 34 | 9筒 |
| 5 | 2条 | 20 | 5条 | 35 | 东 |
| 6 | 2万 | 21 | 5万 | 36 | 发 |
| 7 | 2筒 | 22 | 5筒 | 37 | 北 |
| 8 | 兰 | 23 | 6条 | 38 | 中 |
| 9 | 夏 | 24 | 6万 | 39 | 南 |
| 10 | 3条 | 25 | 6筒 | 40 | 白 |
| 11 | 3万 | 26 | 7条 | 41 | 西 |
| 12 | 3筒 | 27 | 7万 | | |
| 13 | 菊 | 28 | 7筒 | | |
| 14 | 秋 | 29 | 8条 | | |

注意花牌是「植物 + 季节」交替排列的：`梅/春、兰/夏、菊/秋、竹/冬`，不是常见的「梅兰竹菊」连续排列；字牌顺序也是 `东、发、北、中、南、白、西`。这些都以实际图像核对为准。

#### 7.3.4 扑克类别错位与修复

用「逐类代表图」与 COCO 原始标注交叉验证后，确认 YOLO 类别与真实牌面的关系为：

```
源类别 0  → 10♥      源类别 10 → 3♣       源类别 20(59) → 10♦
源类别 1  → 10♠      源类别 11 → 4♦       源类别 21 → 6♦
源类别 2  → 10♣      源类别 12 → 4♥       源类别 22 → 6♥
源类别 3  → 2♦       源类别 13 → 4♠       ...
源类别 4  → 2♥       源类别 14 → 4♣       源类别 52 → Q♣
源类别 5  → 2♠       源类别 15 → 5♦
源类别 6  → 2♣       源类别 16 → 5♥
源类别 7  → 3♦       源类别 17 → 5♠
源类别 8  → 3♥       源类别 18 → 5♣
源类别 9  → 3♠       源类别 19 → 丢弃（1 个 J♦ 噪声框）
```

原始 53 类 → 修复后 **52 类**（52 张标准牌，不含大小王）。完整映射见 `datasets/meta/class_maps.json` 的 `poker.src_to_idx`。

#### 7.3.5 清洗规则与结果

| 规则 | 麻将 | 扑克 |
| --- | ---: | ---: |
| 面积 < 阈值 | 12 | 0 |
| 面积 > 阈值（整排/多牌粘连） | 4,032 | 0 |
| 长宽比异常 | 1,926 | 22 |
| 完全重复 | 37 | 0 |
| 类别噪声框 | 0 | 1 |
| **保留框数** | **47,680** | **5,551** |

清洗后：
- 检测集：train 3,716 张（麻将 2,752 + 扑克 964）、valid 504 张（311 + 193）、test 295 张（167 + 128）。
- 分类裁剪：train 45,083 张、valid 5,245 张、test 2,903 张。

#### 7.3.6 模型辅助补标注

规则清洗会把「整排粘连的大框」整块删掉，导致这些牌暂时没有标签。`scripts/14_autolabel.py` 用第一版检测器 + 分类器做半自动补标：

1. 在训练/验证集上以 `conf=0.25` 推理；
2. 与已有 GT 做 IoU 匹配，未匹配的高分预测作为候选；
3. 分类置信度 ≥ 0.85 才写入 `datasets/det_auto/`；
4. 输出 `report/autolabel.json` 与 `report/autolabel_preview.jpg` 供人工抽查。

> 该步骤**不覆盖原始数据**，`det_auto` 是「清洗 GT + 自动补框」的新数据集，可选用它再微调检测器。

本次实际运行结果（`report/autolabel.json`）：

| 项 | 麻将 | 扑克 |
| --- | ---: | ---: |
| 因整排框被清空、本次恢复的图片 | 457 | 0 |
| GT 被检测器匹配 | 44,638 / 45,330（98.5%） | 4,978 / 4,998（99.6%） |
| 新增标注框 | 823 | 2 |

`datasets/det_auto` 训练集 4,114 张（比清洗版多 457 张）。用它从 v1 微调 12 epoch 后，test mAP50-95 为 0.7935（v1 为 0.7931），但 precision/recall 略低（0.987/0.973 vs 0.993/0.976），因此最终仍采用 v1，微调模型存档在 `models/detector/auto/`。

---

### 7.4 类别体系

- **麻将 42 类**：1–9 条 / 万 / 筒（27）+ 8 张花牌 + 7 张字牌 = 42。
- **扑克 52 类**：2–10、J、Q、K、A × ♦♥♠♣ = 52（不含大小王）。
- 分类器输出索引与类别名的对应关系保存在：
  - `models/classifier_mahjong/classes.json`
  - `models/classifier_poker/classes.json`

---

### 7.5 数据集现状（清洗后）

| 数据集 | 规模 | 说明 |
| --- | --- | --- |
| 扑克检测 | 1,285 张 / 5,574 框 | 修复了类别索引错位、脏类 59、噪声框 |
| 麻将检测 | 3,713 张 / 53,687 框 | 原标注无类别名，按文件名/位置映射 |
| 清洗后 | 麻将 2,752/311/167，扑克 964/193/128（train/valid/test） | 去除整排大框、异常长宽比、重复、极小框 |

> 原图不随仓库分发，`datasets/` 只保留 `meta/`；按 `scripts/10_prepare_dataset.py` 可重建。

### 7.6 模型与训练（原版：检测器 / 分类器 / 环境 / 复现）

#### 7.6.1 检测器

| 项 | 值 |
| --- | --- |
| 结构 | YOLOv8n（COCO 预训练） |
| 输入 | 640×640 |
| 类别 | 2：`mahjong_tile`、`poker_card` |
| 训练轮数 | 40（早停 patience=20） |
| 优化 | AdamW（Ultralytics auto），AMP |
| 增强 | mosaic、mixup、HSV、±8° 旋转、平移、缩放、透视 |

#### 7.6.2 分类器

| 项 | 值 |
| --- | --- |
| 结构 | 深度可分离 CNN（MobileNetV1 风格，无残差） |
| 输入 | 96×96 RGB，归一化到 [-1, 1] |
| 参数量 | 约 0.31 M（int8 约 0.3 MB） |
| 输出 | 麻将 42 / 扑克 52 |
| 损失 | CrossEntropy + label smoothing 0.1 |
| 采样 | `WeightedRandomSampler`（1/√类别频次），缓解花牌样本少 |
| 增强 | 随机旋转（扑克 ±180°，麻将 90° 倍数 + ±12°）、随机裁剪、透视、颜色抖动、随机擦除 |
| 优化 | AdamW，lr 3e-3，cosine，麻将 35 epoch / 扑克 45 epoch |

> 麻将训练在约 30 epoch 时因 Windows 多进程 DataLoader 资源问题中断，best 出现在 epoch 11，之后用 `19_eval_export.py` 从 best.pt 完成测试与导出；结果不受影响。

选择该结构的原因：只使用 Conv2D / DepthwiseConv2D / ReLU / GlobalAvgPool / FC，**全部是 ESP-DL 1.x 原生支持的算子**，方便后续量化与手写 C++ 模型。

#### 7.6.3 环境（M08 报告时口径）

- Windows 10/11，Python 3.10
- PyTorch 2.5.1 + CUDA 12.1，torchvision 0.20.1
- Ultralytics 8.4.x
- GPU：RTX 4060 Laptop 8 GB（CPU 也可跑，但检测器会慢很多）

安装：

```powershell
py -3.10 -m venv .venv
.\.venv\Scripts\python.exe -m pip install torch==2.5.1+cu121 torchvision==0.20.1+cu121 --index-url https://download.pytorch.org/whl/cu121
.\.venv\Scripts\python.exe -m pip install ultralytics opencv-python onnx onnxruntime
```

#### 7.6.4 复现命令（9 步，原版）

```powershell
# 0) 环境自检
.\.venv\Scripts\python.exe scripts\00_check_env.py

# 1) 清洗 + 重映射 + 裁剪（约 3–5 分钟）
.\.venv\Scripts\python.exe scripts\10_prepare_dataset.py --workers 8

# 2) 训练检测器（约 30–50 分钟，RTX 4060）
.\.venv\Scripts\python.exe scripts\12_train_detector.py --epochs 40 --imgsz 640 --batch 16 --workers 8 --cache ram --project runs\det

# 3) 训练分类器
.\.venv\Scripts\python.exe scripts\13_train_classifier.py --domain mahjong --epochs 35
.\.venv\Scripts\python.exe scripts\13_train_classifier.py --domain poker   --epochs 45

# 4) 模型辅助补标注（可选）
.\.venv\Scripts\python.exe scripts\14_autolabel.py

# 5) 端到端评估
.\.venv\Scripts\python.exe scripts\15_eval_pipeline.py --conf 0.35

# 6) int8 量化（ONNX Runtime，PC 验证）
.\.venv\Scripts\python.exe scripts\16_quantize_onnx.py --domain mahjong
.\.venv\Scripts\python.exe scripts\16_quantize_onnx.py --domain poker

# 7) ESP-DL 量化（Python 3.7 环境，导出 ESP32-S3 系数）
.\.venv37\Scripts\python.exe scripts\21_quantize_espdl.py --domain mahjong
.\.venv37\Scripts\python.exe scripts\21_quantize_espdl.py --domain poker

# 8) 汇总指标 / 导出部署包
.\.venv\Scripts\python.exe scripts\18_summary.py
.\.venv\Scripts\python.exe scripts\20_export_espdl_package.py --domain mahjong
.\.venv\Scripts\python.exe scripts\20_export_espdl_package.py --domain poker
```

> 路径含中文时，OpenCV 的 `imread` 会失败。Ultralytics 8.4 已内置多语言文件名支持；若你使用更老的版本，建议先建立 ASCII 目录联接：
> `cmd /c mklink /J D:\cardrecog "D:\大学\制造工程体验"`，然后在 `D:\cardrecog\...` 下运行。

---

### 7.7 训练配置（当前方案）

| 项 | 检测器 | 分类器 |
| --- | --- | --- |
| 模型 | YOLOv8n（2 类） | CardNet（深度可分离 CNN，0.33M） |
| 输入 | 640×640 | 96×96 |
| 轮数 | 40 | 45（早停 12） |
| 优化器 | SGD/AdamW（Ultralytics 默认） | AdamW 3e-3 + cosine |
| 增强 | mosaic / mixup 0.05 / HSV / ±8° / 平移 0.1 / 缩放 0.55 / 透视 | 旋转（麻将 90°±12°、扑克 ±180°）、ResizedCrop 0.62–1.0、透视 0.12、ColorJitter、RandomErasing 0.15 |

CardNet 只用 ESP-DL 支持的算子（Conv2D / BN / ReLU / GlobalAvgPool / FC），通道数取 8 的倍数，BN 推理时折叠——**训练时就想好部署**。

### 7.8 结果（原版，按测试集分列）

> 以下数字由本仓库脚本实际跑出，详细曲线/混淆矩阵见 `runs/` 与 `report/`。

#### 7.8.1 检测器（YOLOv8n，2 类）

| 指标 | 值 |
| --- | ---: |
| Precision | 0.9934 |
| Recall | 0.9756 |
| mAP50 | **0.9866** |
| mAP50-95 | **0.7931** |

| 类别 | mAP50 | mAP50-95 |
| --- | ---: | ---: |
| 麻将牌 | 0.9782 | 0.7562 |
| 扑克牌 | 0.9950 | 0.8300 |

曲线与混淆矩阵：`report/det/results.png`、`report/det/BoxPR_curve.png`、`report/det/confusion_matrix_normalized.png`。

#### 7.8.2 麻将分类器（42 类）

| 指标 | 值 |
| --- | ---: |
| best val top-1 | 0.9689 |
| test top-1 | **0.9753** |
| test top-3 | **0.9962** |
| test 样本 | 2,350 |
| int8 top-1 | 0.9745 |
| int8 大小 | 360.9 KB |

混淆矩阵：`models/classifier_mahjong/confusion_test.png`。

#### 7.8.3 扑克分类器（52 类）

| 指标 | 值 |
| --- | ---: |
| best val top-1 | 0.8002 |
| test top-1 | **0.7866** |
| test top-3 | **0.9638** |
| test 样本 | 553 |
| int8 top-1 | 0.7794 |
| int8 大小 | 366.0 KB |

> 扑克数据集的标注噪声明显高于麻将（部分框画到相邻牌上），因此准确率低于麻将；详见 `report/训练报告.md`。

#### 7.8.4 端到端

| 指标 | 麻将 | 扑克 | 合计 |
| --- | ---: | ---: | ---: |
| GT 框数 | 2,350 | 553 | 2,903 |
| 检出率 | 0.9596 | 0.9964 | 0.9666 |
| 检出框分类正确率 | 0.9818 | 0.7913 | — |
| 端到端正确率 | **0.9421** | **0.7884** | **0.9128** |

可视化：`report/pipeline_*.jpg`。

麻将示例（花牌行，第三张 `秋` 置信度低被标成 `?`）：

![麻将示例](report/demo_mahjong.jpg)

扑克示例（`3♠` 被误判为 `3♣`，其余正确）：

![扑克示例](report/demo_poker.jpg)

---

### 7.9 指标（当前方案口径）

| 指标 | 数值 | 测试集 |
| --- | --- | --- |
| 检测 mAP50 | 0.9866 | 295 张（麻将 167 + 扑克 128） |
| 麻将分类 top-1（同源） | **97.5%** | 与训练同设备、同光照 |
| 麻将分类 top-1（实拍） | **88.7%** | 真实拍摄的照片 |
| 扑克分类 top-1 | 85.8%（52 类初版）/ 96.8%（54 类测试集） | 553 框 |
| 扑克 40% 遮挡 | 69.5% | 遮挡压力测试 |
| 扑克只露角标（55% 遮挡） | 7.1% | 极端情况 |
| 端到端（检测 + 分类） | 麻将 94.2%；扑克 78.8%（52 类版），重训后 96.8%（54 类） | 同源测试集 |

> **重要**：同源 97.5% 与实拍 88.7% 差 9 个点，这 9 个点才是真实体验。
> 遮挡、光照、花色（梅花↔黑桃）是主要误差来源；提升靠补拍真实数据，不靠调参。

### 7.10 复现命令速查

```powershell
python scripts/00_check_env.py
python scripts/10_prepare_dataset.py      # 清洗 + 重映射 + 裁剪
python scripts/12_train_detector.py       # YOLOv8n 2 类
python scripts/13_train_classifier.py     # CardNet
python scripts/14_autolabel.py            # 半自动补标（可选）
python scripts/15_eval_pipeline.py        # 端到端评估
python scripts/16_quantize_onnx.py        # int8 ONNX（可选）
python scripts/21_quantize_espdl.py       # ESP-DL 系数（可选，需 Python 3.7）
```

### 7.11 导出与 ESP32-S3 部署（原版）

#### 7.11.1 已导出文件

| 文件 | 说明 |
| --- | --- |
| `models/detector/best.pt` | 检测器 PyTorch 权重 |
| `models/detector/best_320.onnx` | 320×320 静态 ONNX，适合端侧 |
| `models/detector/best_640.onnx` | 640×640 静态 ONNX，精度参考 |
| `models/classifier_mahjong/classifier.onnx` | 麻将分类 FP32 ONNX，输入 `[1,3,96,96]` |
| `models/classifier_mahjong/classifier_int8.onnx` | 麻将 int8 ONNX（per-channel） |
| `models/classifier_poker/classifier.onnx` | 扑克分类 FP32 ONNX |
| `models/classifier_poker/classifier_int8.onnx` | 扑克 int8 ONNX |
| `firmware/mahjong/espdl_coeff/card_cls.cpp/.hpp` | **ESP-DL int8 系数**（官方 Calibrator 导出） |
| `firmware/mahjong/card_classifier_model.hpp` | **ESP-DL C++ 模型类**（麻将） |
| `firmware/poker/espdl_coeff/card_cls.cpp/.hpp` | ESP-DL int8 系数（扑克） |
| `firmware/poker/card_classifier_model.hpp` | ESP-DL C++ 模型类（扑克） |

#### 7.11.2 接到 02 工程上的推荐路径

1. **检测**：优先用 `ColorDetector`（ESP-DL 自带）找白色/彩色牌面区域，按面积、长宽比过滤；若光照复杂，再把 YOLOv8n 换成 ESP-DL 支持的检测头，或先用颜色法定位。
2. **裁剪 + 缩放**：用 `dl_image.hpp` 的 `resize` / `crop`，把牌面缩放到 96×96，RGB888 → 归一化。
3. **分类**：按 `components/esp-dl/tutorial/quantization_tool_example` 的写法，用 `dl::layer::Conv2D` / `DepthwiseConv2D` / `GlobalAvgPool2D` / `FullyConnected` 搭出 `CardNet`，系数由量化工具导出。
4. **显示**：把分类结果（`3万`、`A♠`）通过 `fb_gfx_print` 画在 LCD 上，检测框用 `who_ai_utils.cpp` 的 `draw_rectangle`。

#### 7.11.3 ESP-DL 量化流程（已实际跑通）

Windows 上官方 `.pyd` 只支持旧版 Python，已用 pyenv 3.7.9 + `.venv37` 跑通：

```powershell
pyenv install 3.7.9
python -m venv .venv37
.\.venv37\Scripts\pip install numpy==1.21.6 onnx==1.9.0 onnxruntime==1.7.0 onnxoptimizer==0.2.6 protobuf==3.20.3 Pillow==9.5.0

.\.venv37\Scripts\python.exe scripts\21_quantize_espdl.py --domain mahjong
.\.venv37\Scripts\python.exe scripts\21_quantize_espdl.py --domain poker
```

脚本会：

1. 用 `optimizer.py` 做 BN 折叠、静态 batch 转动态；
2. 取 200 张 `datasets/cls/<domain>/valid` 做校准；
3. `Calibrator('int8', 'per-channel', 'entropy')` 生成量化表；
4. `export_coefficient_to_cpp(..., 'esp32s3', ...)` 输出 `card_cls.cpp/.hpp`。

实际导出的逐层指数（麻将）：输入 -7，stem -5，f4.dw -3，head -5，FC -4；扑克略有不同。`firmware/*/card_classifier_model.hpp` 已按这些指数写好，层顺序与 `scripts/cardnet.py` 一致：

```
Conv3x3(3→32,s2) → DW/PW(32→64,s2) → DW/PW(64→64,s1)
→ DW/PW(64→96,s2) → DW/PW(96→96,s1)
→ DW/PW(96→128,s2) → DW/PW(128→128,s1)
→ DW/PW(128→192,s2) → DW/PW(192→192,s1)
→ DW/PW(192→256,s1) → Conv1x1(256→512)
→ GlobalAvgPool → FC(512→N)
```

> 说明：C++ 模型尚未在真实 ESP32-S3 上编译/烧录验证；层 API 与指数均按本仓库 ESP-DL 1.x 的实际导出结果编写。

#### 7.11.4 端侧资源估计

| 模型 | 输入 | 参数量 | FP32 | int8 | 备注 |
| --- | --- | ---: | ---: | ---: | --- |
| 分类器 | 96×96×3 | ~0.31 M | ~1.2 MB | ~0.3 MB | 单帧一次 |
| 检测器 | 320×320×3 | ~3.0 M | ~12 MB | ~3 MB | 若端侧跑 YOLO，需评估 Flash/PSRAM 与延迟 |

ESP32-S3 的 8 MB PSRAM 可以同时放下检测器 + 分类器；若只做「颜色定位 + 分类」，则只需分类器的 ~0.3 MB。

---

### 7.12 端侧部署与取舍（当前方案）

ESP-DL 的 int8 系数保留在 `firmware/` 里作为离线实验：

- 麻将分类器 1.28MB → 0.36MB，top-1 97.53% → 97.45%
- 扑克分类器 1.30MB → 0.37MB，top-1 78.66% → 77.94%

**当前正式方案不在板端跑模型**：检测与分类都在电脑上完成，板子只负责渲染、规则和语音。

---

## 8. 规则引擎与语音助手

### 8.1 四条设计原则

1. **不让 LLM 直接改牌**：所有状态变更走 C++ 引擎，引擎校验张数（13/14）、同种牌 ≤4 张、扑克不重复。
2. **不让 LLM 猜牌**：prompt 只给公开信息（四家弃牌/副露、已见牌统计）+ 引擎算好的向听/进张/危险度；对手手牌不可见。
3. **有兜底**：LLM 不可用 → 本地规则建议；读牌失败 → 明确说原因（不是你的回合 / 手牌已 6 张 / 没读到）。
4. **能解释**：危险度给原因（"东有万子副露""对西是现物"），prompt 含对手画像与手牌路线。

### 8.2 麻将规则

- 136 张：万/条/筒各 1–9 ×4，字牌东南西北中发白 ×4
- 胡牌：4 组面子 + 1 对将；或门清七对
- 吃只能吃上家；碰/杠任意
- 8 张花牌主动丢弃
- 不设计分和番型（只判胡/不胡）

### 8.3 Cabo 规则

- 54 张（含大小王，`card >= 52` 可当任意牌），每人 5 张，牌墙 44
- 每回合：抽（牌墙盲抽 / 拿弃牌堆顶）→ 弃一张
- 牌型：五条 > 同花顺 > 四条 > 葫芦 > 同花 > 顺子 > 三条 > 两对 > 一对 > 高牌
- 喊 Cabo 后对手最后一回合，然后亮牌比较
- 计分：Cabo 赢 +2 / 输对方 +2；无 Cabo 赢家 +1；先到 10

### 8.4 建议是怎么算出来的

`Advice()` 在 C++ 里算，LLM 只负责组织语言：

1. 枚举每一张可打的牌
2. 算打后向听数、进张数（剩余张数按已见牌扣减）
3. 算危险度：现物 / 同色副露 / 未见过 / 四张已见
4. 排序：向听 → 进张 → 危险度
5. 生成 prompt：手牌、副露、四家弃牌、对手画像、候选牌明细、规则引擎初判

### 8.5 纠错

- 语音："这张是梅花 3，不是黑桃 3" → `self.correct_card(wrong, right)`，**直接改名，不读摄像头**
- 读牌撞车：先排除已有牌，全撞车才追问（见 2.5）

---

### 8.6 局限与改进

1. **扑克标注噪声 + 红桃/方块混淆**：公开数据集本身存在少量框画到相邻牌上的情况；本项目通过类别重映射与清洗修掉了系统性问题，但个别框仍有噪声。端到端评估中主要错误是 `A♥↔A♦`、`6♥→6♦`、`5♦→5♥` 等红色花色混淆（96×96 下形状差异被压缩），其次才是点数。把输入提高到 128 或单独裁角标做花色分类，是下一步最直接的提升手段。
2. **麻将花牌样本少**：每类约 600 个框（其他类 1,000+），已用重采样缓解；若实际场景花牌多，建议补拍。
3. **真实场景差异**：数据集多为平铺、正面、光照均匀的图；真实牌桌的斜视、反光、遮挡、叠牌仍是主要误差来源。建议用手机自采 300–800 张做微调。
4. **未包含大小王**：扑克数据集没有 Joker，模型输出 52 类；如需 54 类，补 2 类样本后重跑 `13_train_classifier.py --domain poker` 即可。
5. **端侧检测器**：当前检测器是 YOLOv8n，直接上 ESP32-S3 需要额外的检测头适配；更稳妥的方案是「ColorDetector 定位 + 本项目分类器」。

---

## 9. 配置

### 9.1 私有配置（不入库）

`firmware_app/main/APP/net_client.h` 只保留占位符，真实值在同目录 `net_client_local.h`（已被 `.gitignore` 忽略）：

```c
#define BGA4E_WIFI_SSID      "your-2.4g-ssid"
#define BGA4E_WIFI_PASS      "your-password"
#define BGA4E_SERVER_URL     "http://192.168.43.5:8010/api/v1/recognize"
#define BGA4E_DISPLAY_URL    "http://192.168.43.5:8010/api/v1/last"
```

- 缺少该文件时编译会给 `#warning`，能烧录但连不上网
- 换热点/换电脑只需改这一个文件
- 给别人源码时把 `net_client_local.h.example` 一起给

### 9.2 其他可调项

| 配置 | 位置 | 默认 |
| --- | --- | --- |
| 上报周期 | `BGA4E_UPLOAD_PERIOD_MS` | 2000 ms |
| 是否保留 AP | `BGA4E_KEEP_AP` | 0（纯 STA） |
| JPEG 质量 | `camera.c` `jpeg_quality` | 12 |
| 分辨率 | `camera.c` `frame_size` | UXGA 1600×1200 |
| 网关端口 | `start_services.ps1` / `board_gateway.py` | 8010 |
| 视觉端口 | 同上 | 8001 |

### 9.3 后端 LLM（可选）

`backend/.env`（参考 `.env.example`）：

```ini
LLM_API_KEY=
LLM_BASE_URL=https://api.openai.com/v1
LLM_MODEL=gpt-4o-mini
```

不填 Key 时自动使用本地规则，不影响演示。

---

### 9.4 牌局后端与 LLM 助手（原版说明）

`backend/` 对应开题报告「算法和工程部分」的第 2、4 项：

- **第 2 项**：牌局状态后端、实时展示、复盘，并与 ESP32 识别结果连接；
- **第 4 项**：接入 LLM，基于当前牌局给出打牌建议（无 API Key 时自动使用本地向听/进张规则）。

```powershell
cd M08\bga4e\backend
.\.venv\Scripts\python.exe -m uvicorn app.main:app --host 0.0.0.0 --port 8000
```

打开 <http://127.0.0.1:8000>，点右上角“生成演示牌局”即可看到完整牌桌、事件流、复盘和策略建议。详细说明见 [`backend/README.md`](backend/README.md)。

设备端显示固件已经完整收进 [`xiaozhi/`](xiaozhi/)，可直接用 ESP-IDF 5.4.4 编译；小智通过 MCP 工具调用后端的 `get_state/get_advice/set_hand/record_discard`，由小智的 LLM 负责说话、后端负责算牌。

另外已适配 **ESP32-S3-Touch-LCD-4.3C（800×480）**：新增板级 RGB 屏/GT911 触摸/CH32V003 IO 扩展代码和 `mahjong_ui.cc` LVGL 界面，把当前牌局、四家弃牌、手牌和策略建议直接显示在开发板上。用 ESP-IDF 5.4.4 实测编译通过，当前 bin `0x5ec720`，7M app 分区剩余 15%。

## 10. 构建与烧录

### 10.1 环境

| 组件 | 版本 |
| --- | --- |
| ESP-IDF | **5.5.6** |
| Python（固件） | 3.11（`D:\Espressif\python_env\idf5.5_py3.11_env`） |
| Python（训练） | 3.11/3.12 + torch 2.x + ultralytics 8.x |
| 构建脚本 | `xiaozhi/build_display.ps1`、`firmware_app/build_net.ps1` |

### 10.2 显示板

```powershell
cd xiaozhi
.\build_display.ps1                 # 编译
.\build_display.ps1 -p COM4 -b 460800 flash
# 或直接烧已生成的 bin：
# esptool --chip esp32s3 -p COM4 -b 460800 write_flash 0xd000 build_net/ota_data_initial.bin 0x100000 build_net/AiXiaoZhi_Hiwonder.bin     # 烧录
```

脚本会使用独立的 `build_net/` 目录和 `sdkconfig` 副本，不污染 `build/`。

### 10.3 摄像头板

```powershell
cd firmware_app
.\build_net.ps1 build
.\build_net.ps1 -p COM3 -b 460800 flash
# 等价：idf.py -B build_net -DSDKCONFIG=build_net/sdkconfig -p COM3 -b 460800 flash
```

> 脚本必须带 `build` 参数，否则 `idf.py` 只打印用法并退出 0。

### 10.4 网关与视觉服务

```powershell
cd vision_service
.\start_services.ps1
```

脚本会用 DETACHED 方式启动 uvicorn，避免占用当前终端；重复运行会先杀掉旧进程。

### 10.5 牌局后端（可选）

```powershell
cd backend
.\.venv\Scripts\python.exe -m uvicorn app.main:app --host 0.0.0.0 --port 8000
```

### 10.6 常见编译问题

| 现象 | 原因 | 解决 |
| --- | --- | --- |
| 脚本立即退出、无输出 | 少传参数 | `.\build_net.ps1 build` |
| `No module named idf` | 未激活 IDF 环境 | 用仓库脚本（内部已设 PATH） |
| 中文路径报错 | esptool/Windows 编码 | 固件先复制到 ASCII 路径再烧 |
| 组件重复定义 | vendored 与 managed 并存 | 删除 `components/esp32-camera`，用 `idf_component.yml` |

---

## 11. 调试与排障

| 现象 | 可能原因 | 解决 |
| --- | --- | --- |
| 小智没声音 | 板子 DNS 解析失败（`getaddrinfo` 202） | 已内置强制 DNS 223.5.5.5 / 119.29.29.29；重启板子 |
| 点"读牌"没反应 | 提示行被 0.5s 重绘覆盖 / 按钮隐藏 | 已有 6–10 秒常驻提示；真实模式本轮内按钮常显 |
| 总读到已有的牌 | 新牌不在画面里 / 被遮挡 | 看 `/preview` 确认取景；把牌平放、靠近画面中心 |
| 连不上 WiFi | 热点是 5G | 换 2.4G 热点 |
| 摄像头 DMA 失败 | 内部 SRAM 不足 | 用 managed esp32-camera；缓冲放 PSRAM |
| `502` / 空响应 | Python 读了系统代理 | httpx 加 `trust_env=False`（已处理） |
| 打不开 COM4 | 被别的程序占用 | 关掉串口助手/监视器 |
| 板子突然重启 | 打开串口触发 DTR/RTS | 正常现象；烧录时不要同时读串口 |
| 网关 8010 没监听 | 端口被旧进程占用 | `start_services.ps1` 会先清理 |
| 中文显示方块 | 字体子集缺字 | 重跑 `gen_fonts.js` 后再编译 |

---

## 12. 测试与验证

| 项 | 方法 | 结果 |
| --- | --- | --- |
| 检测器 | 295 张测试集 | mAP50 0.9866 |
| 麻将分类（同源） | 2,350 张 | top-1 97.53% |
| 麻将分类（实拍） | 真实照片 | 88.7% |
| 扑克分类 | 553 框 | 85.8%（52 类）/ 96.8%（54 类） |
| 端到端 | 检测 + 分类 | 麻将 94.2%；扑克 78.8%（52 类）/ 96.8%（54 类） |
| 遮挡压力 | 25/40/55/70% 遮挡 | 85.2 / 69.5 / 40.0 / 2.9% |
| 长时间运行 | 多轮牌局连续实测 | 无重启、无内存泄漏 |
| 固件体积 | 4.3C 双 OTA | 4.03 MB / 7.25 MB（余 44%） |

---

## 13. 常见问题

**Q1：不用电脑能玩吗？**
AI 陪玩模式可以（板端引擎自己发牌）；真实牌桌模式需要电脑跑识别。

**Q2：为什么识别要 1–2 秒？**
摄像头每 2 秒拍一帧，识别本身 0.3–0.6 秒。读牌时网关会"等一帧更新的画面"，所以最多等 2 秒。

**Q3：能不能只用一部手机？**
不行，识别需要 YOLO + 分类器，手机端没有对应部署。

**Q4：支持两副牌 / 多人吗？**
当前是两方 Cabo + 四人麻将（一人操作、其余三家为真实玩家或 AI）。

**Q5：为什么有时读错花色？**
模型对这副牌的梅花/黑桃在低光下区分不稳；可在语音里直接纠正（`correct_card`），或用"报手牌"一次性录入。

**Q6：数据/模型能复现吗？**
可以，按第 7.10 节的脚本；原图不入库，需自备数据集。

---

## 14. 许可与致谢

- 本项目为课程项目，未附带开源许可证；如需复用请联系仓库所有者。
- 语音与对话框架基于 [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)。
- 端侧推理参考 ESP-DL 与 `esp_face_recognition` 的工程结构。
- 检测/分类训练基于 [Ultralytics YOLOv8](https://github.com/ultralytics/ultralytics)。

---


### 14.1 数据来源与许可

- 扑克：Roboflow 100 `poker-cards-cxcvz`，CC BY 4.0。
- 麻将：Hugging Face `wzqacky/mahjong_tiles`（真实拍摄），许可请以原仓库页面为准。
- 麻将游戏素材：`pjura/mahjong_souls_tiles`（本项目未直接使用，可作为补充分类数据）。
- 预训练权重：Ultralytics YOLOv8n，AGPL-3.0。

---

<p align="right"><sub>BGA4E · 摄像头识牌 + 规则引擎 + 语音陪练</sub></p>
