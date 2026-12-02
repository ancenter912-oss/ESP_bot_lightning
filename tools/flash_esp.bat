@echo off
chcp 65001 >nul
echo === LightBotESPFlasher (ESP32 / ESP8266) ===
where python >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Python not found. Install Python 3 or use LightBotESPFlasher.exe / the web flasher.
    pause
    exit /b 1
)
python -c "import sys, serial, esptool, cryptography; sys.exit(0 if esptool.__version__ == '5.7.0' and cryptography.__version__ == '50.0.2' and serial.__version__ == '3.5' else 1)" >nul 2>&1
if errorlevel 1 (
    echo [INFO] Installing pyserial, cryptography and pinned esptool 5.7.0...
    python -m pip install pyserial==3.5 cryptography==50.0.2 esptool==5.7.0
)
python "%~dp0esp_flasher.py" %*
