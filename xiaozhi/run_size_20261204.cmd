@echo off
cd /d "C:\Users\Lenovo\Desktop\bga4e\bga4e\xiaozhi"
powershell -NoProfile -ExecutionPolicy Bypass -File "C:\Users\Lenovo\Desktop\bga4e\bga4e\xiaozhi\build_display.ps1" size-components > "C:\Users\Lenovo\Desktop\bga4e\bga4e\xiaozhi\size_components_20261204.log" 2>&1
echo DONE_EXIT_%ERRORLEVEL%>> "C:\Users\Lenovo\Desktop\bga4e\bga4e\xiaozhi\size_components_20261204.log"
