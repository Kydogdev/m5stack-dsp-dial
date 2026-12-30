"""Builds the M5Dial firmware with PlatformIO and exports the merged ESP32-S3
binary to web/firmware/sixten-dial-merged.bin for the ESP Web Tools browser flasher.

Usage:
    python scripts/build_web_firmware.py
"""

from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / ".pio" / "build" / "m5dial"
OUT = ROOT / "web" / "firmware" / "sixten-dial-merged.bin"
PIO_HOME = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
ESPTOOL = PIO_HOME / "packages" / "tool-esptoolpy" / "esptool.py"
BOOT_APP0 = PIO_HOME / "packages" / "framework-arduinoespressif32" / "tools" / "partitions" / "boot_app0.bin"


def main() -> int:
    print("1/2 Building firmware with PlatformIO...")
    r = subprocess.run([sys.executable, "-m", "platformio", "run"], cwd=ROOT)
    if r.returncode != 0:
        return r.returncode

    OUT.parent.mkdir(parents=True, exist_ok=True)
    print(f"2/2 Merging binaries into {OUT.relative_to(ROOT)}...")
    cmd = [
        sys.executable, str(ESPTOOL),
        "--chip", "esp32s3", "merge_bin",
        "-o", str(OUT),
        "--flash_mode", "dio",
        "--flash_freq", "80m",
        "--flash_size", "8MB",
        "0x0000", str(BUILD / "bootloader.bin"),
        "0x8000", str(BUILD / "partitions.bin"),
        "0xe000", str(BOOT_APP0),
        "0x10000", str(BUILD / "firmware.bin"),
    ]
    r = subprocess.run(cmd, cwd=ROOT)
    if r.returncode == 0:
        print(f"Done! {OUT.relative_to(ROOT)} ({OUT.stat().st_size:,} bytes)")
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
