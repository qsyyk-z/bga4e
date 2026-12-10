$ErrorActionPreference = 'Stop'
$f = 'C:\Users\Lenovo\Desktop\bga4e\bga4e\xiaozhi\main\boards\common\mahjong_ui.cc'
$enc = New-Object System.Text.UTF8Encoding($true)   # keep BOM
$txt = [System.IO.File]::ReadAllText($f, [System.Text.Encoding]::UTF8)
$before = @{}
foreach ($t in 'font_puhui_30_4','font_puhui_16_4','font_puhui_14_1') {
    $before[$t] = ([regex]::Matches($txt, [regex]::Escape($t))).Count
}
$txt = $txt.Replace('font_puhui_30_4', 'font_bga_30_4')
$txt = $txt.Replace('font_puhui_16_4', 'font_bga_16_4')
$txt = $txt.Replace('font_puhui_14_1', 'font_bga_14_1')
[System.IO.File]::WriteAllText($f, $txt, $enc)

foreach ($t in $before.Keys) { "replaced {0} x{1}" -f $t, $before[$t] }
$after = @{}
foreach ($t in 'font_bga_30_4','font_bga_16_4','font_bga_14_1','font_puhui_20_4','font_puhui_30_4','font_puhui_16_4','font_puhui_14_1') {
    $after[$t] = ([regex]::Matches($txt, [regex]::Escape($t))).Count
}
"--- after ---"
foreach ($t in $after.Keys) { "  {0}: {1}" -f $t, $after[$t] }
