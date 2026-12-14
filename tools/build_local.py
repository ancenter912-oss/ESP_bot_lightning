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


def find_cli() -> str:
    cli = shutil.which("arduino-cli") or r"C:\Program Files\Arduino CLI\arduino-cli.exe"
    if not Path(cli).exists():
        sys.exit("arduino-cli not found")
    return cli


def sign_and_verify(fw_ver: str, bin_path: Path, sig_path: Path) -> None:
    if not KEY_FILE.exists():
        sys.exit(f"Missing private key: {KEY_FILE}")
    payload = f"{fw_ver}\n".encode("utf-8") + bin_path.read_bytes()
    subprocess.run(["openssl", "dgst", "-sha256", "-sign", str(KEY_FILE), "-out", str(sig_path)], input=payload, check=True)
    subprocess.run(["openssl", "dgst", "-sha256", "-verify", str(PUB_KEY), "-signature", str(sig_path)], input=payload, check=True)


def build_board(cli: str, board: str, channel: str | None) -> None:
    rel, fqbn = BOARDS[board]
    sketch_dir = ROOT / rel
    ino = next(sketch_dir.glob("*.ino"))
    secrets = sketch_dir / "secrets.h"
    if not secrets.exists():
        shutil.copy2(sketch_dir / "secrets.h.example", secrets)
    out_dir = ROOT / "build" / board
    out_dir.mkdir(parents=True, exist_ok=True)
    subprocess.run([cli, "compile", "--fqbn", fqbn, "--output-dir", str(out_dir), str(sketch_dir)], check=True)
    fw_ver = re.search(r'FW_VERSION\s*=\s*"([^"]+)"', ino.read_text(encoding="utf-8")).group(1)
    bin_src = out_dir / f"{ino.name}.bin"
    print(f"[{board}] built v{fw_ver} -> {bin_src} ({bin_src.stat().st_size} bytes)")
    if not channel:
        return
    dst = ROOT / board / ("beta" if channel == "beta" else "")
    dst.mkdir(parents=True, exist_ok=True)
    shutil.copy2(bin_src, dst / "firmware.bin")
    sign_and_verify(fw_ver, dst / "firmware.bin", dst / "firmware.bin.sig")
    if board == "esp32":
        boot_app0 = next((Path.home() / "AppData/Local/Arduino15/packages/esp32").rglob("boot_app0.bin"))
        subprocess.run([
            sys.executable, "-m", "esptool", "--chip", "esp32", "merge-bin", "--target-offset", "0x0",
            "-o", str(dst / "firmware.merged.bin"), "--flash-mode", "dio", "--flash-freq", "40m", "--flash-size", "4MB",
            "0x1000", str(out_dir / f"{ino.name}.bootloader.bin"),
            "0x8000", str(out_dir / f"{ino.name}.partitions.bin"),
            "0xe000", str(boot_app0), "0x10000", str(bin_src),
        ], check=True)
    (dst / "version.txt").write_text(f"{fw_ver}\n", encoding="utf-8", newline="\n")
    print(f"[{board}] published signed v{fw_ver} -> {dst}")


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--board", choices=["esp32", "esp8266", "all"], default="all")
    p.add_argument("--publish", choices=["beta", "stable"], default=None)
    args = p.parse_args()
    cli = find_cli()
    for b in (["esp32", "esp8266"] if args.board == "all" else [args.board]):
        build_board(cli, b, args.publish)
