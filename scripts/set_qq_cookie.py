"""Update QQ Music cookie header in main/qq_music_cookie.h from a cookie text file.
Usage: python scripts/set_qq_cookie.py cookie.txt
"""
import pathlib
import re
import sys


def main():
    if len(sys.argv) < 2:
        print("Usage: python scripts/set_qq_cookie.py <cookie.txt>")
        return 2
    raw = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8").strip()
    if raw.lower().startswith("cookie:"):
        raw = raw.split(":", 1)[1].strip()
    raw = raw.replace("\r", "").replace("\n", "").strip('"').strip("'")
    if "uin=" not in raw or ("qm_keyst=" not in raw and "qqmusic_key=" not in raw):
        print("Cookie missing uin or qm_keyst/qqmusic_key", file=sys.stderr)
        return 1
    esc = raw.replace("\\", "\\\\").replace('"', '\\"')
    out = pathlib.Path(__file__).resolve().parents[1] / "main" / "qq_music_cookie.h"
    out.write_text(f'#pragma once\n#define QQ_MUSIC_COOKIE "{esc}"\n', encoding="utf-8")
    uin = re.search(r"uin=([^;]+)", raw)
    print(f"Wrote {out} (len={len(raw)}, uin={uin.group(1) if uin else '?'})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
