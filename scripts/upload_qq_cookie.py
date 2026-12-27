"""Upload latest QQ Music cookie to CloudBase via HTTPS.
Usage:
  python upload_qq_cookie.py [cookie.txt]
If no file argument given, defaults to cookie.txt in the current directory (or prompts on stdin).
"""
import json
import pathlib
import sys
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[1]
CONF = ROOT / "scripts" / "cookie_cloud_config.json"


def main():
    cfg = json.loads(CONF.read_text(encoding="utf-8"))
    if len(sys.argv) > 1:
        p = pathlib.Path(sys.argv[1])
        if not p.exists():
            print(f"找不到文件: {p}", file=sys.stderr)
            return 2
        raw = p.read_text(encoding="utf-8").strip()
    else:
        default_p = ROOT / "cookie.txt"
        if default_p.exists():
            raw = default_p.read_text(encoding="utf-8").strip()
            print(f"已从默认文件读取: {default_p}")
        else:
            print("请粘贴 Cookie 字符串后回车:")
            raw = input().strip()

    if raw.lower().startswith("cookie:"):
        raw = raw.split(":", 1)[1].strip()
    raw = raw.replace("\r", "").replace("\n", "").strip('"').strip("'")
    if "uin=" not in raw or ("qm_keyst=" not in raw and "qqmusic_key=" not in raw):
        print("警告: Cookie 缺少 uin 或 qm_keyst/qqmusic_key 字段，未上传。", file=sys.stderr)
        return 1

    req = urllib.request.Request(cfg["url_base"], data=raw.encode("utf-8"), method="POST", headers={
        "Content-Type": "text/plain; charset=utf-8",
        "X-Upload-Token": cfg["upload_token"],
    })
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            body = resp.read().decode("utf-8", "replace")
            print(f"上传成功 (HTTP {resp.status}): {body}（长度 {len(raw)} 字符）")
            return 0
    except urllib.error.HTTPError as e:
        print(f"上传失败 HTTP {e.code}: {e.read().decode('utf-8', 'replace')[:200]}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
