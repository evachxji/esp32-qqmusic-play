"""Restore the verified original factory image to 0x20000 only."""
import hashlib
import pathlib
import subprocess
import sys

import serial.tools.list_ports

ROOT = pathlib.Path(__file__).resolve().parents[1]
BIN = ROOT / "backup" / "orig_factory_app.bin"
EXPECTED_SIZE = 5544321
EXPECTED_SHA256 = "f252748ec8c72da81e2ede4ad522a71e4ea16239c12316f1bdf62ae4e3b93ce6"


def find_port():
    ports = [p.device for p in serial.tools.list_ports.comports()
             if p.vid == 0x303A and p.pid == 0x1001]
    return sorted(ports)[0] if ports else None


def run(port, action):
    cmd = [sys.executable, "-m", "esptool", "--chip", "esp32s3", "-p", port,
           "--before", "default_reset", "--after", "watchdog_reset"] + action
    return subprocess.run(cmd, timeout=180).returncode


def main():
    if "--restore" not in sys.argv[1:]:
        print("Usage: python factory-power/flash_factory.py --restore")
        return 2
    data = BIN.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    assert len(data) == EXPECTED_SIZE and digest == EXPECTED_SHA256, f"Bad backup: {len(data)} {digest}"
    port = find_port()
    if not port:
        print("No ESP32-S3 USB-JTAG (303A:1001) port found")
        return 2
    rc = run(port, ["-b", "460800", "write_flash", "0x20000", str(BIN)])
    if rc:
        return rc
    return run(port, ["-b", "460800", "verify_flash", "0x20000", str(BIN)])


if __name__ == "__main__":
    sys.exit(main())