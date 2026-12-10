# 用本机 ESP-IDF 5.5.6 编译 xiaozhi 显示端（只验证，不烧录）
# 独立 build_net 目录 + sdkconfig 副本，不动原有 build/ 和 sdkconfig
$ErrorActionPreference = "Continue"

$env:IDF_PATH = "C:\Espressif\frameworks\esp-idf-v5.5.6"
$env:IDF_TOOLS_PATH = "D:\Espressif"
$env:IDF_PYTHON_ENV_PATH = "D:\Espressif\python_env\idf5.5_py3.11_env"
$env:ESP_ROM_ELF_DIR = "D:\Espressif\tools\esp-rom-elfs\20260528"

$toolPaths = @(
    "D:\Espressif\python_env\idf5.5_py3.11_env\Scripts",
    "D:\Espressif\tools\xtensa-esp-elf\esp-14.2.0_20260121\xtensa-esp-elf\bin",
    "D:\Espressif\tools\cmake\3.30.2\bin",
    "D:\Espressif\tools\ninja\1.12.1",
    "D:\Espressif\tools\idf-exe\1.0.3",
    "D:\Espressif\tools\ccache\4.12.1"
)
$env:PATH = ($toolPaths -join ";") + ";" + $env:PATH
$env:MSYSTEM = ""

Set-Location $PSScriptRoot

if (-not (Test-Path "build_net")) { New-Item -ItemType Directory -Path "build_net" | Out-Null }
if (-not (Test-Path "build_net\sdkconfig")) { Copy-Item "sdkconfig" "build_net\sdkconfig" -Force }

$python = "D:\Espressif\python_env\idf5.5_py3.11_env\Scripts\python.exe"
$idfPy = Join-Path $env:IDF_PATH "tools\idf.py"

# Mirror the app image to ota_1 after a successful flash: this board's OTA
# data may point at ota_1, so flashing only ota_0 leaves the old UI running.
# (ported from build_43c.ps1)
function Write-OtherOtaSlot {
    param([string[]]$IdfArgs)

    $pIndex = [Array]::IndexOf($IdfArgs, "-p")
    if ($pIndex -lt 0) { $pIndex = [Array]::IndexOf($IdfArgs, "--port") }
    if ($pIndex -lt 0 -or $pIndex + 1 -ge $IdfArgs.Count) {
        Write-Host "WARN: no -p/--port given; skipped ota_1 mirror write"
        return
    }

    $port = $IdfArgs[$pIndex + 1]
    $app = Join-Path $PSScriptRoot "build_net\AiXiaoZhi_Hiwonder.bin"
    $esptool = Join-Path $env:IDF_PATH "components\esptool_py\esptool\esptool.py"
    if (-not (Test-Path $app)) {
        Write-Host "WARN: app image not found: $app"
        return
    }

    Write-Host "Writing app to ota_1 (0x840000) so both OTA slots match..."
    & $python $esptool -p $port -b 460800 --before default_reset --after hard_reset write_flash 0x840000 $app
    if ($LASTEXITCODE -ne 0) {
        Write-Host "ERROR: ota_1 mirror write failed"
        exit $LASTEXITCODE
    }
}

& $python $idfPy -B build_net -DSDKCONFIG=build_net/sdkconfig @args
$idfExit = $LASTEXITCODE
if ($idfExit -eq 0 -and ($args -contains "flash")) {
    Write-OtherOtaSlot -IdfArgs $args
}
exit $idfExit
