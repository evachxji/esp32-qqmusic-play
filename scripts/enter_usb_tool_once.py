import os, sys, struct, zlib, pathlib, subprocess, time
import serial.tools.list_ports

ROOT = pathlib.Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
BACKUP_DIR = ROOT / "backup"

def find_port(timeout=0):
    deadline = time.time() + timeout
    while True:
        matches = [p.device for p in serial.tools.list_ports.comports()
                   if p.vid == 0x303A and p.pid == 0x1001]
        if matches:
            return sorted(matches)[0]
        if time.time() >= deadline:
            return None
        time.sleep(0.5)

def run_esptool(port, args, timeout=180):
    cmd = [sys.executable, "-m", "esptool", "--chip", "esp32s3", "-p", port, "-b", "460800"] + args
    env = dict(os.environ, PYTHONIOENCODING="utf-8")
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout, env=env)
    return r.returncode, r.stdout + "\n" + r.stderr

def make_otadata_usb_tool() -> bytes:
    # ota_1 is second OTA slot -> ota_seq = 2
    seq = 2
    seq_bytes = struct.pack("<I", seq)
    crc = zlib.crc32(seq_bytes, 0xFFFFFFFF) & 0xFFFFFFFF
    entry = struct.pack("<I20sII", seq, b"\x00" * 20, 0xFFFFFFFF, crc)
    assert len(entry) == 32
    sector0 = entry.ljust(4096, b"\xff")
    sector1 = b"\xff" * 4096
    return sector0 + sector1


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    port = find_port(timeout=10)
    if not port:
        print("未找到设备串口（若正处于U盘模式，请先按屏幕退出或拔插USB）")
        return 1
    ota = make_otadata_usb_tool()
    tmp = BACKUP_DIR / "otadata_ota1_test.bin"
    BACKUP_DIR.mkdir(exist_ok=True)
    tmp.write_bytes(ota)
    # Validate CRC in self-check before writing
    e0 = struct.unpack("<I20sII", ota[:32])
    assert e0[0] == 2 and e0[3] == (zlib.crc32(struct.pack("<I", 2), 0xFFFFFFFF) & 0xFFFFFFFF)
    rc, out = run_esptool(port, ["--before", "default-reset", "--after", "watchdog-reset", "write-flash", "0xd000", str(tmp)], timeout=60)
    if rc != 0:
        print("写入 otadata 失败：\n", out[-1200:]); return 1
    print("已写入指向 usb_tool (ota_1) 的一次性 otadata，设备重启后应进入选择界面。")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
