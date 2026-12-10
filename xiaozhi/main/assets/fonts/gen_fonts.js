// 生成 BGA4E 用的子集字体（30/16/14 三档，20 档保持小智全量字体不动）
// 用法: node main/assets/fonts/gen_fonts.js
// 需要: lv_font_conv（已在 %TEMP%\lvfc 里 npm install）
const fs = require('fs');
const path = require('path');
const { spawnSync } = require('child_process');

const REPO = path.resolve(__dirname, '..', '..', '..');   // __dirname=main/assets/fonts -> xiaozhi/
const MAIN = path.join(REPO, 'main');
const OUTDIR = path.join(MAIN, 'assets', 'fonts');
fs.mkdirSync(OUTDIR, { recursive: true });
const TTF = path.join(REPO, 'managed_components', '78__xiaozhi-fonts', 'AlibabaPuHuiTi-3-55-Regular.ttf');
const CLI = 'C:\\Users\\Lenovo\\AppData\\Local\\Temp\\lvfc\\node_modules\\lv_font_conv\\lv_font_conv.js';

// 1) 收集字符集：ASCII 可打印 + 全工程源码里出现的非 ASCII + 保险字
function walk(dir, acc) {
  for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
    const p = path.join(dir, e.name);
    if (e.isDirectory()) walk(p, acc);
    else if (/\.(cc|c|h|hpp)$/i.test(e.name) && fs.statSync(p).size < 2 * 1024 * 1024) acc.push(p);
  }
  return acc;
}

const chars = new Set();
for (let c = 0x20; c <= 0x7e; c++) chars.add(String.fromCharCode(c));
for (const f of walk(MAIN, [])) {
  const txt = fs.readFileSync(f, 'utf8');
  for (const ch of txt) {
    const code = ch.codePointAt(0);
    if (code > 0x7e && code < 0x3000 + 0x10000) chars.add(ch);
  }
}
// 保险字：麻将术语/花牌/全角符号，防止网关或未来文案出现没收集到的字
for (const ch of '杠花春夏秋冬兰竹菊板｜／～！？；【】《》－＋％℃') chars.add(ch);

const charset = [...chars].sort().join('');
fs.writeFileSync(path.join(OUTDIR, 'charset.txt'), charset, 'utf8');
console.log(`charset: ${chars.size} chars -> ${path.join(OUTDIR, 'charset.txt')}`);

// 2) 生成三档字体
const jobs = [
  { name: 'font_bga_30_4', size: 30, bpp: 4 },
  { name: 'font_bga_16_4', size: 16, bpp: 4 },
  { name: 'font_bga_14_1', size: 14, bpp: 1 },
];

for (const j of jobs) {
  const out = path.join(OUTDIR, `${j.name}.c`);
  const args = [
    CLI,
    '--font', TTF,
    '--size', String(j.size),
    '--bpp', String(j.bpp),
    '--format', 'lvgl',
    '--lv-font-name', j.name,
    '--lv-include', 'lvgl.h',
    '--no-kerning',
    '--no-compress',
    '--symbols', charset,
    '-o', out,
  ];
  const r = spawnSync(process.execPath, args, { stdio: 'inherit' });
  if (r.status !== 0) { console.error(`FAILED: ${j.name} (exit ${r.status})`); process.exit(1); }
  const kb = (fs.statSync(out).size / 1024).toFixed(1);
  console.log(`ok ${j.name}: ${kb} KB (.c 源文件)`);
}
