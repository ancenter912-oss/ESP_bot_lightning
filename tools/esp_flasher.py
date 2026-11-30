from __future__ import annotations

import argparse
import io
import queue
import re
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Callable, Optional

import esptool
import serial
from serial.tools import list_ports

DEFAULT_BOARD = "esp32"
REPO_RAW_ROOT = "https://raw.githubusercontent.com/ancenter912-oss/ESP_bot_lightning/main"
BOARD_PROFILES = {
    "esp32": {
        "name": "ESP32 (DOIT DevKit V1 / WROOM-32)",
        "chip": "esp32",
        "raw_base": f"{REPO_RAW_ROOT}/esp32",
        "local_dir": "esp32",
        "clean_bin_name": "firmware.merged.bin",
        "keep_bin_name": "firmware.bin",
        "clean_offset": "0x0",
        "keep_offset": "0x10000",
    },
    "esp8266": {
        "name": "ESP8266 (NodeMCU v3 / D1 Mini)",
        "chip": "esp8266",
        "raw_base": f"{REPO_RAW_ROOT}/esp8266",
        "local_dir": "esp8266",
        "clean_bin_name": "firmware.bin",
        "keep_bin_name": "firmware.bin",
        "clean_offset": "0x0",
        "keep_offset": "0x0",
    },
}
BOARD_UI_LABELS = {
    "esp32": "ESP32 (по умолчанию)",
    "esp8266": "ESP8266 (NodeMCU / D1 Mini)",
}
BOARD_UI_HINTS = {
    "esp32": "30-pin DOIT DevKit V1 / ESP-WROOM-32. Если прошивка не стартует — удерживайте кнопку BOOT.",
    "esp8266": "LoLin NodeMCU v3 / Wemos D1 Mini.",
}
ESP32_BOOT_HINT = (
    "Подсказка для ESP32: зажмите кнопку BOOT на плате, нажмите «Прошить» "
    "и отпустите BOOT после начала стирания/записи."
)
USB_UART_HINTS = (
    "ch340",
    "ch341",
    "ch9102",
    "cp210",
    "esp32",
    "ftdi",
    "usb-serial",
    "usb serial",
    "silicon labs",
    "wch",
    "uart",
    "prolific",
)
KNOWN_USB_VIDS = (0x1A86, 0x10C4, 0x0403, 0x067B, 0x303A)
MIN_FIRMWARE_BYTES = 100_000
ESP_IMAGE_MAGIC = 0xE9
ESP32_BOOTLOADER_OFFSET = 0x1000
ESP32_APP_OFFSET = 0x10000


def _emit(log_cb: Optional[Callable[[str], None]], msg: str) -> None:
    if log_cb is not None:
        log_cb(msg)
    elif sys.stdout is not None:
        print(msg, flush=True)


def firmware_bin_name(board: str, keep_config: bool) -> str:
    return BOARD_PROFILES[board]["keep_bin_name" if keep_config else "clean_bin_name"]


def firmware_offset(board: str, keep_config: bool) -> str:
    return BOARD_PROFILES[board]["keep_offset" if keep_config else "clean_offset"]


def get_local_fallback_dir(board: str = DEFAULT_BOARD, keep_config: bool = False) -> Optional[Path]:
    local_dir = BOARD_PROFILES[board]["local_dir"]
    bin_name = firmware_bin_name(board, keep_config)
    candidates: list[Path] = []
    meipass = getattr(sys, "_MEIPASS", None)
    if meipass:
        candidates.append(Path(meipass) / local_dir)
    exe_dir = Path(sys.executable).resolve().parent
    candidates.append(exe_dir / local_dir)
    candidates.append(exe_dir.parent / local_dir)
    script_dir = Path(__file__).resolve().parent
    candidates.append(script_dir.parent / local_dir)
    candidates.append(Path.cwd() / local_dir)
    for path in candidates:
        if (path / bin_name).is_file():
            return path
    return None


def score_serial_port(device: str, description: str, hwid: str, vid: Optional[int] = None) -> int:
    text = f"{device} {description} {hwid}".lower()
    score = 0
    if vid in KNOWN_USB_VIDS:
        score += 50
    for hint in USB_UART_HINTS:
        if hint in text:
            score += 30
            break
    if "bluetooth" in text or "bthenum" in text:
        score -= 40
    if "usb" in text:
        score += 10
    return score


def detect_esp_ports() -> list[dict]:
    found: list[dict] = []
    for p in list_ports.comports():
        device = str(getattr(p, "device", "") or "")
        desc = str(getattr(p, "description", "") or "")
        hwid = str(getattr(p, "hwid", "") or "")
        vid = getattr(p, "vid", None)
        score = score_serial_port(device, desc, hwid, vid)
        found.append(
            {
                "device": device,
                "description": desc,
                "hwid": hwid,
                "vid": vid,
                "score": score,
            }
        )
    found.sort(key=lambda item: (-item["score"], item["device"]))
    return found


def _validate_firmware_bytes(data: bytes, board: str, keep_config: bool) -> None:
    is_merged = board == "esp32" and not keep_config
    min_size = MIN_FIRMWARE_BYTES + (ESP32_APP_OFFSET if is_merged else 0)
    if len(data) < min_size:
        raise ValueError(f"Файл прошивки слишком мал ({len(data)} байт, нужно не меньше {min_size})")
    if is_merged:
        for offset, part in ((ESP32_BOOTLOADER_OFFSET, "загрузчика"), (ESP32_APP_OFFSET, "приложения")):
            if data[offset] != ESP_IMAGE_MAGIC:
                raise ValueError(
                    f"Некорректный объединённый образ ESP32: заголовок {part} по адресу 0x{offset:X} "
                    f"равен 0x{data[offset]:02X}, ожидается 0xE9 (нужен файл firmware.merged.bin)"
                )
    elif data[0] != ESP_IMAGE_MAGIC:
        raise ValueError(
            f"Некорректный заголовок {board.upper()} (0x{data[0]:02X}, ожидается 0xE9, нужен файл firmware.bin)"
        )


def _download_bytes(url: str, timeout: float = 15.0) -> bytes:
    req = urllib.request.Request(
        url,
        headers={
            "User-Agent": "Korotych-ESP-Flasher/1.0",
            "Cache-Control": "no-cache",
        },
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.read()


def fetch_remote_version(board: str = DEFAULT_BOARD, timeout: float = 8.0) -> str:
    url = f"{BOARD_PROFILES[board]['raw_base']}/version.txt"
    raw = _download_bytes(url, timeout=timeout).decode("utf-8", errors="replace").strip()
    match = re.search(r"[0-9]+\.[0-9]+\.[0-9]+", raw)
    return match.group(0) if match else raw[:24]


def fetch_latest_firmware(
    dest_dir: Path,
    board: str = DEFAULT_BOARD,
    keep_config: bool = False,
    local_fallback_dir: Optional[Path] = None,
    log_cb: Optional[Callable[[str], None]] = None,
) -> tuple[Path, str, str]:
    dest_dir.mkdir(parents=True, exist_ok=True)
    bin_name = firmware_bin_name(board, keep_config)
    target_bin = dest_dir / bin_name

    try:
        _emit(log_cb, f"Проверка актуальной версии {board.upper()} на GitHub...")
        ver = fetch_remote_version(board, timeout=10.0)
        _emit(log_cb, f"Скачивание {bin_name} v{ver}...")
        data = _download_bytes(f"{BOARD_PROFILES[board]['raw_base']}/{bin_name}", timeout=60.0)
        _validate_firmware_bytes(data, board, keep_config)
        target_bin.write_bytes(data)
        _emit(log_cb, f"Прошивка v{ver} загружена с GitHub ({len(data)} байт).")
        return target_bin, ver, "GitHub"
    except (urllib.error.URLError, TimeoutError, OSError, ValueError) as exc:
        _emit(log_cb, f"Не удалось загрузить с GitHub ({exc}). Пробуем локальную копию...")

    fallback_dir = local_fallback_dir if local_fallback_dir is not None else get_local_fallback_dir(board, keep_config)
    if fallback_dir is not None:
        local_bin = fallback_dir / bin_name
        local_ver_file = fallback_dir / "version.txt"
        if local_bin.is_file():
            data = local_bin.read_bytes()
            _validate_firmware_bytes(data, board, keep_config)
            target_bin.write_bytes(data)
            ver = "local"
            if local_ver_file.is_file():
                ver = local_ver_file.read_text(encoding="utf-8", errors="replace").strip() or "local"
            _emit(log_cb, f"Используется локальная прошивка v{ver} ({len(data)} байт).")
            return target_bin, ver, "Local"

    raise RuntimeError(
        f"Не удалось скачать прошивку с GitHub, и локальная копия "
        f"{BOARD_PROFILES[board]['local_dir']}/{bin_name} не найдена."
    )


class _LineCaptureStream(io.TextIOBase):
    def __init__(self, log_cb: Optional[Callable[[str], None]]) -> None:
        self._log_cb = log_cb
        self._buf = ""

    def write(self, s: str) -> int:
        if not s:
            return 0
        normalized = s.replace("\r\n", "\n").replace("\r", "\n")
        self._buf += normalized
        while "\n" in self._buf:
            line, self._buf = self._buf.split("\n", 1)
            stripped = line.strip()
            if stripped:
                self._forward(stripped)
        return len(s)

    def flush(self) -> None:
        stripped = self._buf.strip()
        self._buf = ""
        if stripped:
            self._forward(stripped)

    def _forward(self, line: str) -> None:
        if self._log_cb is not None:
            self._log_cb(line)
        elif sys.__stdout__ is not None:
            print(line, file=sys.__stdout__, flush=True)

    def isatty(self) -> bool:
        return False


def run_esptool_args(args: list[str], log_cb: Optional[Callable[[str], None]] = None) -> None:
    capture = _LineCaptureStream(log_cb)
    old_stdout = sys.stdout
    old_stderr = sys.stderr
    sys.stdout = capture
    sys.stderr = capture
    try:
        try:
            esptool.main(args)
        except SystemExit as exc:
            code = exc.code
            if code not in (0, None):
                raise RuntimeError(f"esptool завершился с кодом {code}") from exc
    finally:
        capture.flush()
        sys.stdout = old_stdout
        sys.stderr = old_stderr


def flash_firmware(
    port: str,
    bin_path: Path,
    board: str = DEFAULT_BOARD,
    keep_config: bool = False,
    baud: int = 460800,
    log_cb: Optional[Callable[[str], None]] = None,
) -> None:
    if not port:
        raise ValueError("Не выбран COM-порт")
    if not bin_path.is_file():
        raise FileNotFoundError(f"Файл прошивки не найден: {bin_path}")

    base_args = ["--chip", BOARD_PROFILES[board]["chip"], "--port", port, "--baud", str(baud)]
    offset = firmware_offset(board, keep_config)

    try:
        if not keep_config:
            _emit(log_cb, f"Очистка памяти платы на {port} (erase-flash)...")
            run_esptool_args(base_args + ["erase-flash"], log_cb=log_cb)

        _emit(log_cb, f"Запись прошивки на {port} ({offset}, baud={baud})...")
        run_esptool_args(base_args + ["write-flash", "-z", offset, str(bin_path)], log_cb=log_cb)
    except Exception as exc:
        if board != "esp32":
            raise
        raise RuntimeError(f"{exc}\n{ESP32_BOOT_HINT}") from exc


def verify_boot_status(
    port: str,
    timeout_sec: float = 10.0,
    log_cb: Optional[Callable[[str], None]] = None,
) -> dict:
    _emit(log_cb, "Ожидание перезагрузки платы (2.5 с)...")
    time.sleep(2.5)
    raw_chunks: list[str] = []
    fw_version = ""
    sensor_id = ""
    responded = False

    ser = serial.Serial()
    ser.port = port
    ser.baudrate = 115200
    ser.timeout = 0.4
    ser.dtr = False
    ser.rts = False
    try:
        ser.open()
        deadline = time.time() + timeout_sec
        attempts = 0
        while time.time() < deadline and attempts < 3:
            attempts += 1
            ser.reset_input_buffer()
            ser.write(b"STATUS\n")
            time.sleep(0.8)
            chunk = ser.read(4096).decode("utf-8", errors="replace")
            if chunk:
                raw_chunks.append(chunk)
                ver_m = re.search(r"fw_version:\s*([^\r\n]+)", chunk)
                id_m = re.search(r"sensor_id:\s*([^\r\n]+)", chunk)
                if ver_m:
                    fw_version = ver_m.group(1).strip()
                    responded = True
                if id_m:
                    sensor_id = id_m.group(1).strip()
                if responded:
                    break
    except (serial.SerialException, OSError) as exc:
        _emit(log_cb, f"Проверка STATUS пропущена ({exc}).")
    finally:
        if ser.is_open:
            ser.close()

    return {
        "responded": responded,
        "fw_version": fw_version,
        "sensor_id": sensor_id,
        "raw": "".join(raw_chunks),
    }


def _build_gui_class(initial_board: str = DEFAULT_BOARD):
    import tkinter as tk
    from tkinter import ttk

    class EspFlasherApp(tk.Tk):
        def __init__(self) -> None:
            super().__init__()
            self.title("Korotych ESP — Автопрошивальщик")
            self.geometry("680x630")
            self.minsize(620, 570)
            self._queue: queue.Queue[tuple[str, object]] = queue.Queue()
            self._flashing = False
            self._known_ports: set[str] = set()
            self._ports_data: list[dict] = []
            self._initial_scan_done = False

            self.board_var = tk.StringVar(value=initial_board)
            self.board_hint_var = tk.StringVar(value=BOARD_UI_HINTS[initial_board])
            self.port_var = tk.StringVar(value="")
            self.version_var = tk.StringVar(value="Актуальная прошивка: проверка GitHub...")
            self.port_status_var = tk.StringVar(value="Поиск USB-порта платы...")
            self.keep_config_var = tk.BooleanVar(value=False)
            self.auto_flash_var = tk.BooleanVar(value=False)
            self.banner_var = tk.StringVar(value=self._idle_banner_text())

            self._build_ui()
            self._start_version_check()
            self._poll_queue()
            self._poll_ports()

        def _idle_banner_text(self) -> str:
            return f"Подключите {self.board_var.get().upper()} по USB и нажмите «Прошить»."

        def _build_ui(self) -> None:
            pad = {"padx": 14, "pady": 6}
            top = ttk.Frame(self)
            top.pack(fill="x", **pad)
            ttk.Label(top, text="Korotych ESP — Автопрошивальщик", font=("Segoe UI", 14, "bold")).pack(anchor="w")
            ttk.Label(top, textvariable=self.version_var, font=("Segoe UI", 10)).pack(anchor="w", pady=(2, 0))

            board_box = ttk.LabelFrame(self, text="Платформа")
            board_box.pack(fill="x", **pad)
            board_row = ttk.Frame(board_box)
            board_row.pack(fill="x", padx=10, pady=(6, 2))
            self.board_buttons = []
            for key, label in BOARD_UI_LABELS.items():
                btn = ttk.Radiobutton(
                    board_row,
                    text=label,
                    value=key,
                    variable=self.board_var,
                    command=self._on_board_change,
                )
                btn.pack(side="left", padx=(0, 18))
                self.board_buttons.append(btn)
            ttk.Label(board_box, textvariable=self.board_hint_var, font=("Segoe UI", 9)).pack(
                anchor="w", padx=10, pady=(0, 6)
            )

            port_box = ttk.LabelFrame(self, text="Плата (USB)")
            port_box.pack(fill="x", **pad)
            row = ttk.Frame(port_box)
            row.pack(fill="x", padx=10, pady=8)
            self.port_combo = ttk.Combobox(row, textvariable=self.port_var, state="readonly", width=44)
            self.port_combo.pack(side="left", fill="x", expand=True)
            ttk.Button(row, text="Обновить", command=self._refresh_ports_once).pack(side="left", padx=(8, 0))
            self.port_status_lbl = ttk.Label(port_box, textvariable=self.port_status_var, font=("Segoe UI", 9))
            self.port_status_lbl.pack(anchor="w", padx=10, pady=(0, 8))

            opts = ttk.LabelFrame(self, text="Режим прошивки")
            opts.pack(fill="x", **pad)
            self.keep_config_chk = ttk.Checkbutton(
                opts,
                text="Сохранить настройки Wi-Fi и Telegram (не стирать память)",
                variable=self.keep_config_var,
                command=self._start_version_check,
            )
            self.keep_config_chk.pack(anchor="w", padx=10, pady=(6, 2))
            ttk.Checkbutton(
                opts,
                text="Автоматически прошивать при подключении новой платы",
                variable=self.auto_flash_var,
            ).pack(anchor="w", padx=10, pady=(2, 8))

            act = ttk.Frame(self)
            act.pack(fill="x", **pad)
            self.flash_btn = ttk.Button(
                act,
                text="Прошить актуальную прошивку",
                command=self._on_flash_click,
            )
            self.flash_btn.pack(fill="x", ipady=8)
            self.progress = ttk.Progressbar(act, mode="indeterminate")
            self.progress.pack(fill="x", pady=(8, 0))

            self.banner_lbl = tk.Label(
                self,
                textvariable=self.banner_var,
                font=("Segoe UI", 10, "bold"),
                bg="#EEF4FF",
                fg="#1E3A5F",
                padx=10,
                pady=8,
                anchor="w",
                justify="left",
                wraplength=620,
            )
            self.banner_lbl.pack(fill="x", padx=14, pady=6)

            log_frame = ttk.LabelFrame(self, text="Журнал прошивки")
            log_frame.pack(fill="both", expand=True, padx=14, pady=(2, 12))
            self.log_text = tk.Text(
                log_frame,
                height=10,
                state="disabled",
                font=("Consolas", 9),
                wrap="word",
            )
            scroll = ttk.Scrollbar(log_frame, command=self.log_text.yview)
            self.log_text.configure(yscrollcommand=scroll.set)
            scroll.pack(side="right", fill="y")
            self.log_text.pack(side="left", fill="both", expand=True, padx=4, pady=4)

        def _on_board_change(self) -> None:
            self.board_hint_var.set(BOARD_UI_HINTS[self.board_var.get()])
            self._set_banner(self._idle_banner_text(), "info")
            self._start_version_check()
            self._refresh_ports_once()

        def _append_log(self, msg: str) -> None:
            self.log_text.configure(state="normal")
            self.log_text.insert("end", msg + "\n")
            self.log_text.see("end")
            self.log_text.configure(state="disabled")

        def _set_banner(self, text: str, kind: str = "info") -> None:
            palette = {
                "info": ("#EEF4FF", "#1E3A5F"),
                "ok": ("#E7F8ED", "#14532D"),
                "err": ("#FDECEC", "#7F1D1D"),
            }
            bg, fg = palette.get(kind, palette["info"])
            self.banner_var.set(text)
            self.banner_lbl.configure(bg=bg, fg=fg)

        def _start_version_check(self) -> None:
            board = self.board_var.get()
            keep_config = self.keep_config_var.get()
            short = board.upper()
            self.version_var.set(f"Актуальная прошивка {short}: проверка GitHub...")

            def worker() -> None:
                try:
                    ver = fetch_remote_version(board, timeout=8.0)
                    text = f"Актуальная прошивка {short} на GitHub: v{ver}"
                except Exception:
                    fb = get_local_fallback_dir(board, keep_config)
                    if fb is not None and (fb / "version.txt").is_file():
                        lv = (fb / "version.txt").read_text(encoding="utf-8", errors="replace").strip()
                        text = f"Офлайн-режим: локальная прошивка {short} v{lv}"
                    else:
                        text = f"GitHub недоступен для {short} (проверьте интернет перед прошивкой)"
                self._queue.put(("version", (board, keep_config, text)))

            threading.Thread(target=worker, daemon=True).start()

        def _selected_device(self) -> str:
            val = self.port_var.get().strip()
            if not val:
                return ""
            return val.split(" ", 1)[0].strip()

        def _refresh_ports_once(self) -> None:
            if self._flashing:
                return
            ports = detect_esp_ports()
            self._ports_data = ports
            labels = [f"{p['device']} — {p['description']}" for p in ports]
            self.port_combo["values"] = labels

            current_dev = self._selected_device()
            current_devs = {p["device"] for p in ports}
            new_usb_devs = [p["device"] for p in ports if p["device"] not in self._known_ports and p["score"] > 0]

            if ports:
                if current_dev in current_devs:
                    for lbl in labels:
                        if lbl.startswith(current_dev + " "):
                            self.port_var.set(lbl)
                            break
                else:
                    self.port_var.set(labels[0])
                best = ports[0]
                if best["score"] > 0:
                    self.port_status_var.set(f"Плата найдена: {best['device']} ({best['description']})")
                else:
                    self.port_status_var.set(f"Найден порт {best['device']} (не похоже на CH340/CP2102/CH9102)")
            else:
                self.port_var.set("")
                self.port_status_var.set(
                    f"Подключите плату {self.board_var.get().upper()} по USB (драйвер CH340/CP2102/CH9102)..."
                )

            if self._initial_scan_done and self.auto_flash_var.get() and new_usb_devs:
                target_dev = new_usb_devs[0]
                for lbl in labels:
                    if lbl.startswith(target_dev + " "):
                        self.port_var.set(lbl)
                        break
                self._known_ports = current_devs
                self._on_flash_click()
                return

            self._known_ports = current_devs
            self._initial_scan_done = True

        def _poll_ports(self) -> None:
            self._refresh_ports_once()
            self.after(2000, self._poll_ports)

        def _set_controls_busy(self, busy: bool) -> None:
            state = "disabled" if busy else "normal"
            self.flash_btn.configure(state=state)
            self.keep_config_chk.configure(state=state)
            for btn in self.board_buttons:
                btn.configure(state=state)
            self.port_combo.configure(state="disabled" if busy else "readonly")

        def _on_flash_click(self) -> None:
            if self._flashing:
                return
            board = self.board_var.get()
            port = self._selected_device()
            if not port:
                self._set_banner(
                    f"Не найден COM-порт. Подключите {board.upper()} по USB и попробуйте снова.", "err"
                )
                return
            keep_config = self.keep_config_var.get()
            self._flashing = True
            self._set_controls_busy(True)
            self.progress.start(12)
            self._set_banner(f"Идёт прошивка {board.upper()} на {port}... Не отключайте USB-кабель.", "info")
            self._append_log(
                f"=== Старт прошивки {BOARD_PROFILES[board]['name']} на {port} (erase_all={not keep_config}) ==="
            )

            def log(msg: str) -> None:
                self._queue.put(("log", msg))

            def worker() -> None:
                try:
                    with tempfile.TemporaryDirectory(prefix="korotych_esp_") as tmp:
                        bin_path, ver, src = fetch_latest_firmware(
                            Path(tmp),
                            board=board,
                            keep_config=keep_config,
                            log_cb=log,
                        )
                        flash_firmware(
                            port=port,
                            bin_path=bin_path,
                            board=board,
                            keep_config=keep_config,
                            log_cb=log,
                        )
                        status = verify_boot_status(port=port, log_cb=log)
                        self._queue.put(("done", (True, ver, src, keep_config, status)))
                except Exception as exc:
                    self._queue.put(("done", (False, str(exc), "", keep_config, {})))

            threading.Thread(target=worker, daemon=True).start()

        def _poll_queue(self) -> None:
            try:
                while True:
                    kind, payload = self._queue.get_nowait()
                    if kind == "log":
                        self._append_log(str(payload))
                    elif kind == "version":
                        board, keep_config, text = payload
                        if board == self.board_var.get() and keep_config == self.keep_config_var.get():
                            self.version_var.set(text)
                    elif kind == "done":
                        ok, info, src, keep_config, status = payload
                        self._flashing = False
                        self.progress.stop()
                        self._set_controls_busy(False)
                        if ok:
                            if not keep_config:
                                msg = (
                                    f"ГОТОВО! Прошита v{info} ({src}). Подключитесь с телефона к Wi-Fi "
                                    "«Korotych-Light-Setup» для настройки и одобрите датчик в боте."
                                )
                            else:
                                ver_txt = status.get("fw_version") or info
                                msg = f"ГОТОВО! Обновлено до v{ver_txt} ({src}), настройки Wi-Fi сохранены."
                            self._set_banner(msg, "ok")
                            self._append_log("=== УСПЕШНО ===")
                        else:
                            self._set_banner(f"ОШИБКА: {info}", "err")
                            self._append_log(f"=== ОШИБКА: {info} ===")
            except queue.Empty:
                pass
            self.after(100, self._poll_queue)

    return EspFlasherApp


def run_cli_flash(port: Optional[str], keep_config: bool, baud: int, board: str = DEFAULT_BOARD) -> int:
    print(f"[INFO] Платформа: {BOARD_PROFILES[board]['name']}")
    if not port:
        ports = detect_esp_ports()
        if not ports:
            print(f"[ERROR] COM-порты не найдены. Подключите плату {board.upper()} по USB.")
            return 1
        port = ports[0]["device"]
        print(f"[INFO] Выбран порт: {port} ({ports[0]['description']})")

    try:
        with tempfile.TemporaryDirectory(prefix="korotych_esp_") as tmp:
            bin_path, ver, src = fetch_latest_firmware(Path(tmp), board=board, keep_config=keep_config)
            flash_firmware(port=port, bin_path=bin_path, board=board, keep_config=keep_config, baud=baud)
            status = verify_boot_status(port=port)
    except Exception as exc:
        print(f"[ERROR] {exc}")
        return 1

    if status.get("responded"):
        print(f"[OK] Прошито v{ver} ({src}), плата ответила: fw={status['fw_version']} id={status['sensor_id']}")
    else:
        print(f"[OK] Прошито v{ver} ({src}). Плата готова (для новой платы откроется Wi-Fi Korotych-Light-Setup).")
    return 0


def run_self_test() -> int:
    from unittest import mock

    assert score_serial_port("COM4", "USB-SERIAL CH340 (COM4)", "USB VID:PID=1A86:7523", 0x1A86) >= 80
    assert score_serial_port("COM5", "Silicon Labs CP2102 USB to UART Bridge", "USB VID:PID=10C4:EA60", 0x10C4) >= 80
    assert score_serial_port("COM6", "USB-Enhanced-SERIAL CH9102 (COM6)", "USB VID:PID=1A86:55D4", 0x1A86) >= 80
    assert score_serial_port("COM7", "ESP32 USB JTAG", "USB VID:PID=303A:1001", 0x303A) >= 80
    assert score_serial_port("COM1", "Standard Serial over Bluetooth link", "BTHENUM", None) < 0

    logs: list[str] = []
    calls: list[list[str]] = []

    def record_call(args: list[str]) -> None:
        calls.append(list(args))
        print("Hash of data verified.")

    def make_blob(size: int, magic_offsets: tuple[int, ...]) -> bytes:
        blob = bytearray(b"\xff" * size)
        for offset in magic_offsets:
            blob[offset] = ESP_IMAGE_MAGIC
        return bytes(blob)

    app_blob = make_blob(MIN_FIRMWARE_BYTES + 16, (0,))
    merged_blob = make_blob(
        ESP32_APP_OFFSET + MIN_FIRMWARE_BYTES + 16, (ESP32_BOOTLOADER_OFFSET, ESP32_APP_OFFSET)
    )
    cases = (
        ("esp32", False, "firmware.merged.bin", merged_blob, "0x0"),
        ("esp32", True, "firmware.bin", app_blob, "0x10000"),
        ("esp8266", False, "firmware.bin", app_blob, "0x0"),
        ("esp8266", True, "firmware.bin", app_blob, "0x0"),
    )

    with tempfile.TemporaryDirectory(prefix="korotych_selftest_") as tmp:
        tmp_path = Path(tmp)
        for index, (board, keep_config, bin_name, blob, offset) in enumerate(cases):
            fb_dir = tmp_path / f"fallback{index}"
            fb_dir.mkdir()
            (fb_dir / bin_name).write_bytes(blob)
            (fb_dir / "version.txt").write_text("1.0.99\n", encoding="utf-8")

            with mock.patch.object(sys.modules[__name__], "_download_bytes", side_effect=OSError("offline")):
                bin_path, ver, src = fetch_latest_firmware(
                    tmp_path / f"out{index}",
                    board=board,
                    keep_config=keep_config,
                    local_fallback_dir=fb_dir,
                    log_cb=logs.append,
                )
            assert bin_path.is_file() and bin_path.name == bin_name
            assert ver == "1.0.99" and src == "Local"

            calls.clear()
            with mock.patch.object(esptool, "main", side_effect=record_call):
                flash_firmware("COM9", bin_path, board=board, keep_config=keep_config, log_cb=logs.append)
            base = ["--chip", board, "--port", "COM9", "--baud", "460800"]
            expected = [base + ["write-flash", "-z", offset, str(bin_path)]]
            if not keep_config:
                expected.insert(0, base + ["erase-flash"])
            assert calls == expected, calls

        invalid = (
            ("esp32", False, merged_blob[:ESP32_BOOTLOADER_OFFSET] + b"\x00" + merged_blob[ESP32_BOOTLOADER_OFFSET + 1:]),
            ("esp32", False, merged_blob[:ESP32_APP_OFFSET] + b"\x00" + merged_blob[ESP32_APP_OFFSET + 1:]),
            ("esp32", False, app_blob),
            ("esp32", True, merged_blob),
            ("esp8266", False, b"\x00" * (MIN_FIRMWARE_BYTES + 16)),
            ("esp8266", False, app_blob[:1024]),
        )
        for board, keep_config, blob in invalid:
            rejected = False
            try:
                _validate_firmware_bytes(blob, board, keep_config)
            except ValueError:
                rejected = True
            assert rejected, (board, keep_config, len(blob))

        bad_dir = tmp_path / "bad"
        bad_dir.mkdir()
        (bad_dir / "firmware.merged.bin").write_bytes(b"\x00" * len(merged_blob))
        failed = False
        with mock.patch.object(sys.modules[__name__], "_download_bytes", side_effect=OSError("offline")):
            try:
                fetch_latest_firmware(tmp_path / "out_bad", local_fallback_dir=bad_dir, log_cb=logs.append)
            except ValueError:
                failed = True
        assert failed

        dummy_bin = tmp_path / "dummy.bin"
        dummy_bin.write_bytes(app_blob)

        def fake_fail(args: list[str]) -> None:
            raise SystemExit(2)

        for board in BOARD_PROFILES:
            message = ""
            with mock.patch.object(esptool, "main", side_effect=fake_fail):
                try:
                    flash_firmware("COM9", dummy_bin, board=board, log_cb=logs.append)
                except RuntimeError as exc:
                    message = str(exc)
            assert message
            assert (ESP32_BOOT_HINT in message) == (board == "esp32"), message

    captured: list[str] = []
    with mock.patch.object(esptool, "main", side_effect=record_call):
        run_esptool_args(["version"], log_cb=captured.append)
    assert any("Hash of data verified." in line for line in captured)

    print("[SELF-TEST] PASS: port scoring, ESP32/ESP8266 validation, fallback, flash args, and esptool capture verified.")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Korotych ESP32 / ESP8266 Auto Flasher")
    parser.add_argument("--self-test", action="store_true", help="Run unit self-tests without hardware")
    parser.add_argument("--cli", action="store_true", help="Run headless CLI flashing")
    parser.add_argument(
        "--board", choices=["esp32", "esp8266"], default=DEFAULT_BOARD, help="Target board (default: esp32)"
    )
    parser.add_argument("--port", help="COM port (auto-detected if omitted)")
    parser.add_argument("--keep-config", action="store_true", help="Do not erase flash before writing")
    parser.add_argument("--baud", type=int, default=460800, help="Flash baud rate (default: 460800)")
    args = parser.parse_args()

    if args.self_test:
        return run_self_test()
    if args.cli:
        return run_cli_flash(args.port, args.keep_config, args.baud, args.board)

    app_cls = _build_gui_class(args.board)
    app = app_cls()
    app.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
