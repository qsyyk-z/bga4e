# 用本机 ESP-IDF 5.5.6 编译 firmware_app（不需要板子）
# 单独使用 build_net 目录 + 独立的 sdkconfig 副本，不动原有 build/ 和 sdkconfig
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

& $python $idfPy -B build_net -DSDKCONFIG=build_net/sdkconfig @args
exit $LASTEXITCODE
