@echo off
cd /d "C:\Users\Lenovo\Desktop\bga4e\bga4e\firmware_app"
powershell -NoProfile -ExecutionPolicy Bypass -File "C:\Users\Lenovo\Desktop\bga4e\bga4e\firmware_app\build_net.ps1" -p COM3 flash > "C:\Users\Lenovo\Desktop\bga4e\bga4e\firmware_app\flash_uxga_20261204.log" 2>&1
echo DONE_EXIT_%ERRORLEVEL%>> "C:\Users\Lenovo\Desktop\bga4e\bga4e\firmware_app\flash_uxga_20261204.log"
