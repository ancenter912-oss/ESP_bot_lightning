#!/usr/bin/env python
"""Local zero-CI builder & signer for ESP32 and ESP8266 firmware."""
from __future__ import annotations

import argparse, re, shutil, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KEY_FILE = Path.home() / ".korotych-ota" / "ota_signing_private.pem"
PUB_KEY = ROOT / "ota_public.pem"
BOARDS = {
    "esp32": ("esp32/light_sensor_esp32_opto", "esp32:esp32:esp32:PartitionScheme=default"),
    "esp8266": ("esp8266/light_sensor_esp8266_opto", "esp8266:esp8266:nodemcuv2:eesz=4M1M"),
}


def find_tool(name: str, fallbacks: tuple[str, ...]) -> str:
    found = shutil.which(name)
    if found:
        return found
    for p in fallbacks:
        if Path(p).exists():
            return p
    sys.exit(f"{name} not found in PATH or known locations")


def find_boot_app0() -> Path:
    base = Path.home() / "AppData/Local/Arduino15/packages/esp32/hardware/esp32"
    exact = base / "2.0.17/tools/partitions/boot_app0.bin"
    if exact.exists():
        return exact
    hits = sorted(base.rglob("boot_app0.bin"))
    if not hits:
        sys.exit(f"boot_app0.bin not found under {base}")
    return hits[-1]


def sign_and_verify(openssl: str, fw_ver: str, bin_path: Path, sig_path: Path) -> None:
    if not KEY_FILE.exists():
        sys.exit(f"Missing private key: {KEY_FILE}")
    payload = f"{fw_ver}\n".encode("utf-8") + bin_path.read_bytes()
    subprocess.run([openssl, "dgst", "-sha256", "-sign", str(KEY_FILE), "-out", str(sig_path)], input=payload, check=True)
    subprocess.run([openssl, "dgst", "-sha256", "-verify", str(PUB_KEY), "-signature", str(sig_path)], input=payload, check=True)


def build_board(cli: str, openssl: str | None, board: str, channel: str | None) -> None:
    rel, fqbn = BOARDS[board]
    sketch_dir = ROOT / rel
    ino = next(sketch_dir.glob("*.ino"))
    secrets = sketch_dir / "secrets.h"
    if channel or not secrets.exists():
        shutil.copy2(sketch_dir / "secrets.h.example", secrets)
    out_dir = ROOT / "build" / board
    out_dir.mkdir(parents=True, exist_ok=True)
    subprocess.run([cli, "compile", "--fqbn", fqbn, "--output-dir", str(out_dir), str(sketch_dir)], check=True)
    fw_ver = re.search(r'FW_VERSION\s*=\s*"([^"]+)"', ino.read_text(encoding="utf-8")).group(1)
    bin_src = out_dir / f"{ino.name}.bin"
    print(f"[{board}] built v{fw_ver} -> {bin_src} ({bin_src.stat().st_size} bytes)")
    if not channel:
        return
    sig_tmp = out_dir / "firmware.bin.sig"
    sign_and_verify(openssl, fw_ver, bin_src, sig_tmp)
    merged_tmp = out_dir / "firmware.merged.bin"
    if board == "esp32":
        subprocess.run([
            sys.executable, "-m", "esptool", "--chip", "esp32", "merge-bin", "--target-offset", "0x0",
            "-o", str(merged_tmp), "--flash-mode", "dio", "--flash-freq", "40m", "--flash-size", "4MB",
            "0x1000", str(out_dir / f"{ino.name}.bootloader.bin"),
            "0x8000", str(out_dir / f"{ino.name}.partitions.bin"),
            "0xe000", str(find_boot_app0()), "0x10000", str(bin_src),
        ], check=True)
    dst = ROOT / board / ("beta" if channel == "beta" else "")
    dst.mkdir(parents=True, exist_ok=True)
    shutil.copy2(bin_src, dst / "firmware.bin")
    shutil.copy2(sig_tmp, dst / "firmware.bin.sig")
    if board == "esp32":
        shutil.copy2(merged_tmp, dst / "firmware.merged.bin")
    (dst / "version.txt").write_text(f"{fw_ver}\n", encoding="utf-8", newline="\n")
    print(f"[{board}] published signed v{fw_ver} -> {dst}")


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--board", choices=["esp32", "esp8266", "all"], default="all")
    p.add_argument("--publish", choices=["beta", "stable"], default=None)
    args = p.parse_args()
    cli = find_tool("arduino-cli", (r"C:\Program Files\Arduino CLI\arduino-cli.exe",))
    openssl = find_tool("openssl", (r"C:\Program Files\Git\usr\bin\openssl.exe", r"C:\Program Files\Git\mingw64\bin\openssl.exe")) if args.publish else None
    for b in (["esp32", "esp8266"] if args.board == "all" else [args.board]):
        build_board(cli, openssl, b, args.publish)
