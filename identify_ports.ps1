# identify_ports.ps1 - tell which firmware each COM port is running
# Usage: .\identify_ports.ps1            (checks all ports)
#        .\identify_ports.ps1 -Ports COM3,COM4
# Safe: opens with DTR/RTS disabled, read-only, 3s per port.
param([string[]]$Ports)

$ErrorActionPreference = "Continue"

if (-not $Ports) {
    $Ports = [System.IO.Ports.SerialPort]::GetPortNames() | Sort-Object -Unique
}

$rows = @()
foreach ($p in $Ports) {
    $buf = ""
    $note = ""
    try {
        $sp = New-Object System.IO.Ports.SerialPort $p, 115200, 'None', 8, 'One'
        $sp.DtrEnable = $false      # never reset the board
        $sp.RtsEnable = $false
        $sp.ReadTimeout = 300
        $sp.Open()
        $sw = [Diagnostics.Stopwatch]::StartNew()
        while ($sw.Elapsed.TotalSeconds -lt 3) {
            try { $buf += $sp.ReadExisting() } catch {}
            Start-Sleep -Milliseconds 80
        }
        $sp.Close()
    } catch {
        $note = "open failed: " + $_.Exception.Message
    }

    $board = "unknown"
    if ($buf -match 'BGA4E|CARD_RESULT|CAMERA:|net_display|NET: ') { $board = "CAMERA board" }
    elseif ($buf -match 'MahjongMcp|OpusResampler|MCP: Add tool|SystemInfo|WifiStation|Xiaozhi|xiaozhi|Application|LVGL|lvgl|Board:') { $board = "DISPLAY (xiaozhi)" }
    elseif ($buf.Length -lt 10) { $board = "silent (download mode / not booted)" }

    $rows += [pscustomobject]@{
        Port  = $p
        Board = $board
        Bytes = $buf.Length
        Note  = $note
    }
}

$rows | Format-Table -AutoSize | Out-String -Width 120
Write-Host ""
Write-Host "Legend:"
Write-Host "  CAMERA board      -> firmware_app (bga4e.bin), has camera + small SPI LCD"
Write-Host "  DISPLAY (xiaozhi) -> xiaozhi (AiXiaoZhi_Hiwonder.bin), 4.3C 800x480 screen"
Write-Host "  To find the physical port: unplug one board, run again, see which port disappears."
