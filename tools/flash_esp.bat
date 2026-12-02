@echo off
chcp 65001 >nul
echo === LightBotESPFlasher (ESP32 / ESP8266) ===
where python >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Python not found. Install Python 3 or use LightBotESPFlasher.exe / the web flasher.
    pause
    exit /b 1
)
python -c "import sys, serial, esptool, cryptography; sys.exit(0 if int(esptool.__version__.split('.')[0]) >= 5 else 1)" >nul 2>&1
if errorlevel 1 (
    echo [INFO] Installing pyserial, cryptography and esptool 5+...
    python -m pip install --upgrade pyserial cryptography "esptool>=5"
)
python "%~dp0esp_flasher.py" %*
