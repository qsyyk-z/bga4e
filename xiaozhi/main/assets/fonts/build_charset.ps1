$ErrorActionPreference = 'Stop'
$root = 'C:\Users\Lenovo\Desktop\bga4e\bga4e\xiaozhi\main'
$files = Get-ChildItem $root -Recurse -Include *.cc,*.c,*.h,*.hpp | Where-Object { $_.Length -lt 2MB }

$set = New-Object 'System.Collections.Generic.HashSet[int]'
# 1) 可打印 ASCII
for ($c = 0x20; $c -le 0x7E; $c++) { [void]$set.Add($c) }
# 2) 全工程源码里出现的所有非 ASCII 字符（覆盖界面文案 + 引擎动态字符串）
foreach ($f in $files) {
    $txt = [System.IO.File]::ReadAllText($f.FullName, [System.Text.Encoding]::UTF8)
    foreach ($ch in $txt.ToCharArray()) {
        $code = [int][char]$ch
        if ($code -gt 0x7E) { [void]$set.Add($code) }
    }
}
# 3) 保险字：网关/串口/未来文案可能用到、但源码里暂时没有的
$safety = '杠花春夏秋冬梅兰竹菊板｜／～！？；【】《》－＋％℃·—…“”‘’（）【】、。，：；'
foreach ($ch in $safety.ToCharArray()) { [void]$set.Add([int][char]$ch) }

$sorted = $set | Sort-Object
$sb = New-Object System.Text.StringBuilder
foreach ($c in $sorted) { [void]$sb.Append([char]$c) }
$out = 'C:\Users\Lenovo\Desktop\bga4e\bga4e\xiaozhi\main\assets\fonts\charset.txt'
[System.IO.File]::WriteAllText($out, $sb.ToString(), (New-Object System.Text.UTF8Encoding($false)))
"字符总数: $($sorted.Count)（含 ASCII 95 个）"
"写入: $out"
