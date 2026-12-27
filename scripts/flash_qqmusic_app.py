"""Flash integrated desktop-power firmware ONLY to factory (0x20000).
Never writes bootloader/partition table/otadata/nvs/ota_0/assets, never erase-flash.
"""
import hashlib
import subprocess
import sys
import time
import pathlib

import serial.tools.list_ports

ROOT = pathlib.Path(__file__).resolve().parents[1]
BIN = ROOT / "build" / "desktop_power.bin"
LIMIT = 0x650000


def find_port():
    ports = [p.device for p in serial.tools.list_ports.comports() if p.vid == 0x303A and p.pid == 0x1001]
    return sorted(ports)[0] if ports else None


def run_esptool(port, extra, timeout=180):
    cmd = [sys.executable, "-m", "esptool", "--chip", "esp32s3", "-p", port] + extra
    r = subprocess.run(cmd, capture_output=True, timeout=timeout)
    out = (r.stdout + b"\n" + r.stderr).decode("utf-8", "replace")
    return r.returncode, out


def main():
    size = BIN.stat().st_size
    assert size <= LIMIT, f"image too large: {size} > {LIMIT}"
    print(f"Image {BIN} size={size} (0x{size:x}), sha256={hashlib.sha256(BIN.read_bytes()).hexdigest()}", flush=True)

    port = None
    deadline = time.time() + 240
    while time.time() < deadline:
        port = find_port()
        if port:
            break
        time.sleep(1.0)
    if not port:
        print("WAIT_TIMEOUT: 未在 240 秒内检测到 303A:1001 串口。请插好 USB 数据线或让板子进入选择器/下载模式后重跑。", flush=True)
        return 2

    print(f"Found USB-JTAG port {port}, starting flash to 0x20000 only...", flush=True)
    rc, out = run_esptool(port, [
        "-b", "460800",
        "--before", "default_reset", "--after", "no_reset",
        "write_flash", "0x20000", str(BIN),
    ], timeout=240)
    print(out[-1500:], flush=True)
    if rc != 0:
        print(f"FLASH_FAILED write rc={rc}", flush=True)
        return rc

    port_v = find_port()
    if not port_v:
        print("COM port did not reappear after write reset", flush=True)
        return 3
    rc, out = run_esptool(port_v, [
        "--before", "default_reset", "--after", "watchdog_reset",
        "verify_flash", "0x20000", str(BIN),
    ], timeout=120)
    print(out[-1200:], flush=True)
    if rc != 0:
        print(f"VERIFY_FAILED rc={rc}", flush=True)
        return rc

    print("FLASH_OK: 已写入并校验 0x20000 (factory)，watchdog-reset 完成。", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
