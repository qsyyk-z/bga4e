# BGA4E 子集字体（30 / 16 / 14 三档）

## 为什么有这个目录

原本用的 `78__xiaozhi-fonts` 组件里，`font_puhui_30_4 / 16_4 / 14_1` 各带**整套 6700+ 汉字**，
三档合计 3.5 MB，占固件一半。而牌局界面真正用到的字只有几百个。

这里用 `lv_font_conv` 从同一个 TTF（`AlibabaPuHuiTi-3-55-Regular.ttf`）按**字符集子集**重新生成：

| 文件 | 字号 / bpp | 编译后 | 原来是 |
|---|---|---|---|
| `font_bga_30_4.c` | 30 px / 4bpp | 353 KB | 2,454 KB |
| `font_bga_16_4.c` | 16 px / 4bpp | 126 KB | 858 KB |
| `font_bga_14_1.c` | 14 px / 1bpp | 44 KB | 281 KB |

**`font_puhui_20_4`（正文 + 小智聊天回复）保持全量不动** —— 聊天内容里的中文是任意的，
子集化会显示成方块。这一档 1.2 MB 保留。

## 字符集怎么来的

`gen_fonts.js` 会自动扫描 `xiaozhi/main` 下所有 `.cc/.c/.h/.hpp`，收集：
1. 可打印 ASCII（0x20–0x7E）
2. 源码里出现过的**所有**非 ASCII 字符（界面文案 + 引擎返回的动态字符串）
3. 少量保险字（杠/花/春夏秋冬/兰竹菊/全角符号 等）

结果写到 `charset.txt`（约 970 字），再交给 `lv_font_conv` 生成三个 `.c`。

## 以后加了新的界面文案怎么办

**必须重跑生成脚本**，否则新字会显示成方块：

```powershell
# 依赖（只需装一次，装到临时目录即可）
cd $env:TEMP\lvfc; npm i lv_font_conv@1.5.3

cd C:\Users\Lenovo\Desktop\bga4e\bga4e\xiaozhi
node main\assets\fonts\gen_fonts.js
```

然后照常 `.\build_display.ps1 -p COMx flash`。

新文案只影响 30/16/14 三档；20 档是全量字体，不用管。

## 验证覆盖是否完整

子集字体缺字时 LVGL 会画成方块。判断方法只有一个：把界面点一遍，看有没有豆腐块。
快速自查可以看 `charset.txt` 里是否包含该字：

```powershell
$s = Get-Content main\assets\fonts\charset.txt -Raw -Encoding UTF8; $s.Contains('新加的字')
```

## 回退

把 `mahjong_ui.cc` 里的 `font_bga_30_4 / 16_4 / 14_1` 改回 `font_puhui_30_4 / 16_4 / 14_1`，
再把 `main/CMakeLists.txt` 里那三行 `.c` 删掉即可（或直接 `git checkout` 这两个文件）。
