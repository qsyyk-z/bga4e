# Start BGA4E services via WMI (detached, survives terminal/session close)
# Usage: .\start_services.ps1
$ErrorActionPreference = "Continue"

$vs = if ($PSScriptRoot) { $PSScriptRoot } else { "D:\code\bga4e_ref\vision_service" }

# venv python under a non-ASCII path, built from char codes to keep this file ASCII
$py = "D:\" + [char]0x8BAD + [char]0x7EC3 + "\venv\Scripts\python.exe"
if (-not (Test-Path $py)) { Write-Host "python not found: $py"; exit 1 }

# free ports
foreach ($port in 8001, 8010) {
    Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue | ForEach-Object {
        try { Stop-Process -Id $_.OwningProcess -Force -ErrorAction Stop; Write-Host "freed $port (PID $($_.OwningProcess))" } catch {}
    }
}
Start-Sleep -Seconds 2

$cmdV = 'cmd /c ""' + $py + '" -u -m uvicorn app:app --host 0.0.0.0 --port 8001 --app-dir "' + $vs + '" > "' + $vs + '\vision_run.log" 2>&1"'
$cmdG = 'cmd /c ""' + $py + '" -u -m uvicorn board_gateway:app --host 0.0.0.0 --port 8010 --app-dir "' + $vs + '" > "' + $vs + '\gateway_run.log" 2>&1"'

$r1 = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = $cmdV }
$r2 = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = $cmdG }
Write-Host ("vision  : rc={0} pid={1}" -f $r1.ReturnValue, $r1.ProcessId)
Write-Host ("gateway : rc={0} pid={1}" -f $r2.ReturnValue, $r2.ProcessId)

$ip = (Get-NetIPAddress -AddressFamily IPv4 |
       Where-Object { $_.IPAddress -notlike '127.*' -and $_.IPAddress -notlike '169.254.*' } |
       Select-Object -First 1).IPAddress
Write-Host "PC IP   : $ip"
Write-Host "Gateway : http://$($ip):8010"
Write-Host "Waiting 8s for startup..."
Start-Sleep -Seconds 8

foreach ($port in 8001, 8010) {
    $c = Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue
    if ($c) { Write-Host "port $port : listening (PID $($c.OwningProcess))" } else { Write-Host "port $port : DOWN" }
}
