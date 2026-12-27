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
    orig_bp = BACKUP_DIR / "original_boot_ptable.bin"
    if not orig_bp.exists():
        print("未找到备份文件: ", orig_bp)
        return 2
    bp = orig_bp.read_bytes()
    assert len(bp) == 0x9000 and bp[0] == 0xE9
    tmp = BACKUP_DIR / "_restore_boot_ptable.bin"
    tmp.write_bytes(bp)
    port = find_port(timeout=60)
    if not port:
        print("未找到设备串口")
        return 1
    print("恢复原 bootloader 和分区表，并擦除 usb_tool 分区与 otadata...")
    rc, out1 = run_esptool(port, ["--before", "default-reset", "--after", "no-reset-stub", "erase-region", "0xd000", "0x2000"], timeout=60)
    if rc != 0:
        print(out1[-1000:]); return 1
    rc, out2 = run_esptool(port, ["--before", "default-reset", "--after", "watchdog-reset", "write-flash", "0x0", str(tmp)], timeout=60)
    if rc != 0:
        print(out2[-1000:]); return 1
    # Partition table restored from backup 0x0..0x9000 already contains original 0x8000 partition table.
    # Erase usb_tool app area to return flash to original state.
    rc, out3 = run_esptool(port, ["--before", "default-reset", "--after", "watchdog-reset", "erase-region", "0xec0000", "0x140000"], timeout=60)
    print("恢复完成（rc=%d）" % rc)
    return 0 if rc == 0 else 1

if __name__ == "__main__":
    raise SystemExit(main())
