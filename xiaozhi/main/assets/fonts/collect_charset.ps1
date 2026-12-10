$ErrorActionPreference = 'Stop'
$root = 'C:\Users\Lenovo\Desktop\bga4e\bga4e\xiaozhi\main'
$files = Get-ChildItem $root -Recurse -Include *.cc,*.c,*.h,*.hpp | Where-Object { $_.Length -lt 2MB }
$chars = New-Object 'System.Collections.Generic.HashSet[int]'
foreach ($f in $files) {
    $txt = [System.IO.File]::ReadAllText($f.FullName, [System.Text.Encoding]::UTF8)
    foreach ($ch in $txt.ToCharArray()) {
        $code = [int][char]$ch
        if ($code -gt 0x7E) { [void]$chars.Add($code) }
    }
}
$sorted = $chars | Sort-Object
$sb = New-Object System.Text.StringBuilder
foreach ($c in $sorted) { [void]$sb.Append([char]$c) }
$out = 'C:\Users\Lenovo\Desktop\bga4e\bga4e\xiaozhi\main\assets\fonts\charset_base.txt'
New-Item -ItemType Directory -Force -Path (Split-Path $out) | Out-Null
[System.IO.File]::WriteAllText($out, $sb.ToString(), (New-Object System.Text.UTF8Encoding($false)))
"扫描文件数: $($files.Count)"
"非ASCII 唯一字符数: $($sorted.Count)"
"字符集文件: $out  ($([math]::Round((Get-Item $out).Length/1KB,1)) KB)"
Write-Output '--- 前 120 个字 ---'
($sb.ToString().Substring(0, [Math]::Min(120, $sb.Length)))
