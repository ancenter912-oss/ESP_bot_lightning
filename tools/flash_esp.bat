@echo off
chcp 65001 >nul
echo === Korotych ESP Auto Flasher (ESP32 / ESP8266) ===
where python >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Python не найден. Установите Python 3 или используйте Korotych-ESP-Flasher.exe / Web-прошивальщик.
    pause
    exit /b 1
)
python -c "import sys, serial, esptool; sys.exit(0 if int(esptool.__version__.split('.')[0]) >= 5 else 1)" >nul 2>&1
if errorlevel 1 (
    echo [INFO] Установка pyserial и esptool 5+...
    python -m pip install --upgrade pyserial "esptool>=5"
)
python "%~dp0esp_flasher.py" %*
