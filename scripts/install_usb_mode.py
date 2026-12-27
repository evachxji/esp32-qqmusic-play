import hashlib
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

def run_esptool(port, args, timeout=600):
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
    BACKUP_DIR.mkdir(exist_ok=True)
    boot_bin = BACKUP_DIR / "usb_hook_bootloader.bin"
    pt_bin = BACKUP_DIR / "partition_table.bin"
    app_bin = BACKUP_DIR / "usb_mode_tool.bin"
    for p in (boot_bin, pt_bin, app_bin):
        assert p.exists(), f"缺少构建产物: {p}"
    assert boot_bin.stat().st_size <= 0x8000, "bootloader 超出 0x0..0x8000"
    assert app_bin.stat().st_size <= 0x140000, "app 超出 usb_tool 分区"

    print("正在查找 ESP32-S3 USB 串口 (VID 303A PID 1001)...")
    port = find_port(timeout=600)
    if not port:
        print("600 秒内未发现设备串口。请拔插一次 USB 数据线后重试。")
        return 2
    print(f"找到设备串口: {port}，先备份原厂控制区 (0x0..0x20000，含 NVS/otadata)...")
    rc, out = run_esptool(port, ["--before", "default-reset", "--after", "watchdog-reset", "read-flash", "0x0", "0x20000", str(BACKUP_DIR / "last_orig_control.bin")], timeout=120)
    # Note: read-flash --after hard-reset resets back to factory after read; below write does its own reset
    if rc != 0:
        print("备份失败，已终止（未写入任何数据）：\n", out[-1500:])
        return 1
    bak_path = BACKUP_DIR / "last_orig_control.bin"
    data = bak_path.read_bytes()
    assert len(data) == 0x20000
    assert data[0] == 0xE9, f"bootloader 魔数异常: {data[0]:#x}"
    orig_bp = BACKUP_DIR / "original_boot_ptable.bin"
    if not orig_bp.exists():
        orig_bp.write_bytes(data[:0x9000])
        print(f"已保存原厂 bootloader+分区表纯净备份: {orig_bp}")
    print(f"当前 0x0..0x20000 备份: {bak_path}")

    # Erase otadata only (0xd000, 0x2000) so post-install boot cleanly enters original factory
    print("清理 otadata（不影响 NVS/WiFi 密码），随后写入 bootloader、分区表和 usb_tool 分区...")
    rc, out1 = run_esptool(port, ["--before", "default-reset", "--after", "no-reset-stub", "erase-region", "0xd000", "0x2000"], timeout=60)
    if rc != 0:
        print("erase-region 失败，已终止：\n", out1[-1500:])
        return 1

    write_args = [
        "--before", "default-reset", "--after", "watchdog-reset",
        "write-flash",
        "--flash-mode", "dio", "--flash-freq", "80m", "--flash-size", "16MB",
        "0x0", str(boot_bin),
        "0x8000", str(pt_bin),
        "0xec0000", str(app_bin),
    ]
    rc, out2 = run_esptool(port, write_args, timeout=600)
    (BACKUP_DIR / "install_write_log.txt").write_text(out2, encoding="utf-8")
    if rc != 0:
        print("写入失败：\n", out2[-2000:])
        print("可运行恢复脚本: python scripts/restore_usb_mode.py")
        return 1
    print("写入成功！")
    print("\n".join([l for l in out2.splitlines() if ("Hash of data verified" in l or "Done" in l or "Hard resetting" in l)]))
    report = {
        "bootloader_sha256": hashlib.sha256(boot_bin.read_bytes()).hexdigest(),
        "partition_table_sha256": hashlib.sha256(pt_bin.read_bytes()).hexdigest(),
        "usb_tool_sha256": hashlib.sha256(app_bin.read_bytes()).hexdigest(),
    }
    (BACKUP_DIR / "install_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("新固件引导已就绪，设备正在重启进入原桌面。")
    return 0

if __name__ == "__main__":
    import json
    raise SystemExit(main())

