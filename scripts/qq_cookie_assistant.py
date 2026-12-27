"""QQ Music Cookie auto-capture & upload assistant (left live console + right WebView2 browser)."""
import ctypes
import ctypes.wintypes
import datetime
import hashlib
import json
import pathlib
import re
import sys
import threading
import time
import urllib.parse
import urllib.request

import webview

APP_TITLE = "QQ音乐 Cookie 自动上传"
CONSOLE_TITLE = "Cookie 抓取进度控制台"
BROWSER_TITLE = "QQ音乐登录窗口（在此扫码或登录）"

CONSOLE_HTML = r"""<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8">
<style>
* { box-sizing: border-box; }
body { margin: 0; height: 100vh; display: flex; flex-direction: column; background: #0f172a; color: #e2e8f0;
       font-family: "Microsoft YaHei", "Segoe UI", sans-serif; overflow: hidden; user-select: text; }
.hdr { padding: 12px 14px 10px; border-bottom: 1px solid #1e293b; background: #0b1220; display: flex; align-items: center; gap: 10px; }
.logo { width: 28px; height: 28px; border-radius: 7px; background: linear-gradient(180deg,#36d68c,#129e56);
        display: flex; align-items: center; justify-content: center; color: #fff; font-weight: bold; font-size: 17px; }
.hdr h1 { font-size: 14.5px; margin: 0; font-weight: 600; }
.hdr .sub { font-size: 11px; color: #94a3b8; margin-top: 2px; }
.banner { margin: 10px 12px 8px; padding: 10px 11px; border-radius: 9px; border: 1px solid #334155; background: #1e293b; }
.banner .t { font-size: 13.5px; font-weight: 700; }
.banner .s { font-size: 11.5px; color: #cbd5e1; margin-top: 4px; line-height: 1.45; word-break: break-all; }
.banner.ok { background: #052e1b; border-color: #16a34a; color: #86efac; }
.banner.ok .s { color: #bbf7d0; }
.banner.err { background: #350d14; border-color: #e11d48; color: #fda4af; }
.banner.err .s { color: #fecdd3; }
.banner.warn { background: #332408; border-color: #d97706; color: #fcd34d; }
.banner.info { background: #0c2d48; border-color: #0284c7; color: #7dd3fc; }
.sec { font-size: 11px; color: #94a3b8; padding: 3px 14px 4px; letter-spacing: 1px; }
.steps { padding: 0 12px; }
.step { display: flex; align-items: flex-start; gap: 8px; padding: 6px 8px; background: #162033; border-radius: 7px; margin-bottom: 5px; }
.dot { width: 18px; height: 18px; border-radius: 50%; flex: none; text-align: center; line-height: 18px; font-size: 11px; margin-top: 1px;
       background: #334155; color: #cbd5e1; }
.step .body { flex: 1; min-width: 0; }
.step .name { font-size: 12px; font-weight: 600; }
.step .note { font-size: 11px; color: #94a3b8; margin-top: 2px; line-height: 1.35; word-break: break-all; }
.step.ok .dot { background: #16a34a; color: #fff; }
.step.err .dot { background: #e11d48; color: #fff; }
.step.running .dot { background: #0284c7; color: #fff; }
.step.warn .dot { background: #d97706; color: #fff; }
.chips { padding: 4px 12px 6px; display: flex; flex-wrap: wrap; gap: 5px; }
.chip { font-size: 11px; padding: 2px 7px; border-radius: 10px; background: #1e293b; color: #94a3b8; border: 1px solid #334155; }
.chip.on { background: #052e1b; color: #86efac; border-color: #16a34a; }
.chip.off { background: #1e1b2e; color: #cbd5e1; }
.btns { display: flex; gap: 8px; padding: 5px 12px 9px; }
button { flex: 1; border: 0; border-radius: 8px; padding: 9px 6px; font-size: 12.5px; font-weight: 600; cursor: pointer; color: #fff; }
.btn-primary { background: #16a34a; }
.btn-primary:hover { background: #15803d; }
.btn-sec { background: #334155; }
.btn-sec:hover { background: #475569; }
.logs { flex: 1; overflow-y: auto; margin: 0 12px 12px; padding: 8px 9px; background: #090f1c; border: 1px solid #1e293b;
        border-radius: 8px; font-family: Consolas, "Courier New", monospace; font-size: 11.5px; line-height: 1.5; }
.line { word-break: break-all; white-space: pre-wrap; margin-bottom: 2px; }
.ts { color: #64748b; }
.info { color: #dbeafe; } .ok { color: #4ade80; } .warn { color: #fbbf24; } .err { color: #fb7185; }
</style></head>
<body>
<div class="hdr">
  <div class="logo">♪</div>
  <div><h1>Cookie 抓取进度控制台</h1><div class="sub">左侧实时进度 · 右侧窗口登录 QQ 音乐</div></div>
</div>
<div id="banner" class="banner info"><div class="t" id="bt">正在初始化…</div><div class="s" id="bs"></div></div>
<div class="sec">处理步骤</div>
<div class="steps" id="steps"></div>
<div class="chips" id="chips"></div>
<div class="btns">
  <button class="btn-primary" onclick="doForce()">立即抓取并上传</button>
  <button class="btn-sec" onclick="doCopy()">复制当前 Cookie</button>
</div>
<div class="sec">运行日志</div>
<div class="logs" id="logs"></div>
<script>
function esc(s) { return String(s == null ? '' : s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;'); }
window.renderConsole = function(st) {
  var b = document.getElementById('banner');
  b.className = 'banner ' + (st.banner.kind || 'info');
  document.getElementById('bt').textContent = st.banner.title || '';
  document.getElementById('bs').textContent = st.banner.sub || '';
  var names = {cookie:'1. 抓取登录窗口 Cookie', fields:'2. 识别关键登录字段', vkey:'3. 验证 Cookie 可用性（取链测试）', upload:'4. 上传云端并回读核对'};
  var order = ['cookie','fields','vkey','upload'];
  var icon = {pending:'·', running:'…', ok:'✓', err:'✕', warn:'!'};
  var sh = '';
  order.forEach(function(k) {
    var s = st.steps[k] || {state:'pending', note:''};
    sh += '<div class="step ' + esc(s.state) + '"><div class="dot">' + (icon[s.state] || '·') + '</div>' +
          '<div class="body"><div class="name">' + esc(names[k]) + '</div>' +
          '<div class="note">' + esc(s.note) + '</div></div></div>';
  });
  document.getElementById('steps').innerHTML = sh;
  var fields = st.fields || {};
  var fh = '';
  Object.keys(fields).forEach(function(k) {
    fh += '<span class="chip ' + (fields[k] ? 'on' : 'off') + '">' + esc(k) + (fields[k] ? ' ✓' : ' ✗') + '</span>';
  });
  document.getElementById('chips').innerHTML = fh;
  var lh = '';
  (st.logs || []).forEach(function(row) {
    lh += '<div class="line"><span class="ts">[' + esc(row[0]) + ']</span> <span class="' + esc(row[1]) + '">' + esc(row[2]) + '</span></div>';
  });
  var box = document.getElementById('logs');
  box.innerHTML = lh;
  box.scrollTop = box.scrollHeight;
};
function api() { return window.pywebview ? window.pywebview.api : null; }
function doForce() { var a = api(); if (a) a.force_upload(); else alert('接口尚未就绪，请稍候'); }
function doCopy() { var a = api(); if (a) a.copy_cookie(); else alert('接口尚未就绪，请稍候'); }
</script>
</body></html>"""


class ConsoleState:
    def __init__(self):
        self.lock = threading.RLock()
        self.rev = 0
        self.stop = False
        self.logs = []
        self.fields = {}
        self.steps = {
            "cookie": {"state": "pending", "note": "等待右侧窗口打开 QQ 音乐…"},
            "fields": {"state": "pending", "note": "尚未开始"},
            "vkey": {"state": "pending", "note": "尚未开始"},
            "upload": {"state": "pending", "note": "尚未开始"},
        }
        self.banner = {"kind": "info", "title": "等待在右侧窗口登录 QQ 音乐", "sub": "登录成功后左侧会自动推进步骤，无需手动操作。"}
        self.last_cookie = ""
        self.force_event = threading.Event()

    def log(self, msg, level="info"):
        ts = datetime.datetime.now().strftime("%H:%M:%S")
        with self.lock:
            self.logs.append((ts, level, str(msg)))
            if len(self.logs) > 300:
                self.logs = self.logs[-300:]
            self.rev += 1

    def set_step(self, key, state, note):
        with self.lock:
            self.steps[key] = {"state": state, "note": note}
            self.rev += 1

    def set_fields(self, fields):
        with self.lock:
            self.fields = dict(fields)
            self.rev += 1

    def set_banner(self, kind, title, sub=""):
        with self.lock:
            self.banner = {"kind": kind, "title": title, "sub": sub}
            self.rev += 1

    def snapshot(self):
        with self.lock:
            return json.dumps({
                "banner": self.banner, "steps": self.steps, "fields": self.fields, "logs": self.logs[-200:],
            }, ensure_ascii=False)


class ConsoleApi:
    def __init__(self, st):
        self.st = st

    def force_upload(self):
        self.st.force_event.set()
        self.st.log("手动点击「立即抓取并上传」", "warn")
        return True

    def copy_cookie(self):
        ck = self.st.last_cookie
        if not ck:
            self.st.log("当前还没有抓到 Cookie，无法复制", "warn")
            return False
        try:
            import tkinter as tk
            r = tk.Tk()
            r.withdraw()
            r.clipboard_clear()
            r.clipboard_append(ck)
            r.update()
            r.destroy()
            self.st.log(f"已复制当前 Cookie 到剪贴板（{len(ck)} 字符）", "ok")
            return True
        except Exception as e:
            self.st.log(f"复制到剪贴板失败: {e}", "err")
            return False


def load_cloud_cfg():
    base_dir = pathlib.Path(sys.executable).resolve().parent if getattr(sys, "frozen", False) else pathlib.Path(__file__).resolve().parent
    external = base_dir / "cookie_cloud_config.json"
    if external.exists():
        return json.loads(external.read_text(encoding="utf-8"))
    meipass = pathlib.Path(getattr(sys, "_MEIPASS", base_dir))
    return json.loads((meipass / "cookie_cloud_config.json").read_text(encoding="utf-8"))


def get_icon_path():
    base_dir = pathlib.Path(getattr(sys, "_MEIPASS", pathlib.Path(__file__).resolve().parent))
    p = base_dir / "cookie_tool_icon.ico"
    return str(p) if p.exists() else None


def safe_call(fn, timeout, label, st):
    box = {}
    def _run():
        try:
            box["v"] = fn()
        except Exception as e:
            box["e"] = f"{type(e).__name__}: {e}"
    th = threading.Thread(target=_run, daemon=True)
    th.start()
    th.join(timeout)
    if th.is_alive():
        st.log(f"{label} 超过 {timeout}s 未返回（WebView2 忙或阻塞），本轮跳过", "warn")
        return None, "timeout"
    if "e" in box:
        return None, box["e"]
    return box.get("v"), None


def build_cookie_header(cookies):
    by_name = {}
    for c in cookies:
        items = []
        if hasattr(c, "items"):
            # pywebview create_cookie returns SimpleCookie: {name: Morsel}
            for name, m in c.items():
                val = getattr(m, "value", m)
                dom = m.get("domain", "") if hasattr(m, "get") else ""
                items.append((name, val, dom or ""))
        elif isinstance(c, dict):
            items.append((c.get("name"), c.get("value"), c.get("domain") or ""))
        else:
            items.append((getattr(c, "name", None), getattr(c, "value", None), getattr(c, "domain", "") or ""))
        for name, val, dom in items:
            if not name or val is None or val == "null":
                continue
            if name not in by_name or dom in (".qq.com", "y.qq.com"):
                by_name[name] = val
    return "; ".join(f"{k}={v}" for k, v in sorted(by_name.items()))


def extract_uin_str(ck):
    m = re.search(r"(?:^|;\s*)uin=([^;]+)", ck)
    if not m:
        return ""
    return "".join(ch for ch in m.group(1) if ch.isdigit())


def verify_cookie_vkey(ck):
    uin = extract_uin_str(ck)
    if not uin:
        return False, "Cookie 中未提取到数字 uin"
    payload = {
        "req_0": {"module": "vkey.GetVkeyServer", "method": "CgiGetVkey",
                  "param": {"guid": "2796982635", "songmid": ["0034Etaa3kFVkn"], "songtype": [0],
                            "uin": uin, "loginflag": 1, "platform": "20"}},
        "comm": {"uin": int(uin), "format": "json", "ct": 24, "cv": 0},
    }
    url = ("https://u.y.qq.com/cgi-bin/musicu.fcg?format=json&inCharset=utf8&outCharset=utf-8&notice=0"
           "&platform=yqq.json&needNewCode=0&data=" + urllib.parse.quote(json.dumps(payload, separators=(",", ":"))))
    req = urllib.request.Request(url, headers={
        "Cookie": ck, "Referer": "https://y.qq.com/",
        "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Safari/537.36",
    })
    try:
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        with opener.open(req, timeout=15) as resp:
            raw = resp.read().decode("utf-8", "replace")
        r = json.loads(raw)
        top_code = r.get("code")
        r0 = r.get("req_0") or {}
        r0_code = r0.get("code")
        data = r0.get("data") or {}
        mi = data.get("midurlinfo") or []
        first = mi[0] if mi else {}
        purl = first.get("purl") or ""
        song_code = first.get("code")
        if len(purl) > 50:
            return True, f"取链成功（code={top_code}/{r0_code}，purl 长度={len(purl)}，VIP 链有效）"
        msg = first.get("msg") or data.get("msg") or r0.get("msg") or ""
        detail = f"取链未返回有效地址：顶层 code={top_code}, req_0.code={r0_code}, 单曲 code={song_code}, purl={len(purl)}"
        if msg:
            detail += f", 提示={str(msg)[:60]}"
        detail += "。可稍等自动重试或点按钮立即重试"
        return False, detail
    except Exception as e:
        return False, f"请求取链接口出错: {type(e).__name__}: {str(e)[:140]}"


def expiry_str(ck):
    m = re.search(r"psrf_access_token_expiresAt=(\d+)", ck)
    if not m:
        return "未找到 psrf_access_token_expiresAt 字段"
    dt = datetime.datetime.fromtimestamp(int(m.group(1)))
    return "到期时间 " + dt.strftime("%Y-%m-%d %H:%M")


def upload_and_verify_cloud(cfg, ck):
    req = urllib.request.Request(cfg["url_base"], data=ck.encode("utf-8"), method="POST", headers={
        "Content-Type": "text/plain; charset=utf-8",
        "X-Upload-Token": cfg["upload_token"],
    })
    with urllib.request.urlopen(req, timeout=30) as resp:
        body = resp.read().decode("utf-8", "replace")
        status = resp.status
    if status != 200 or not body.startswith("OK"):
        return False, f"云端 POST 返回 status={status}, body={body[:160]}"

    sep = "&" if "?" in cfg["url_base"] else "?"
    read_url = cfg["url_base"] + sep + "k=" + urllib.parse.quote(str(cfg["read_token"]), safe="")
    with urllib.request.urlopen(read_url, timeout=20) as resp2:
        back = resp2.read().decode("utf-8", "replace")
    if back != ck:
        return False, f"POST 成功但云端回读不一致（本地 {len(ck)} / 云端 {len(back)} 字符）"
    sha = hashlib.sha256(ck.encode()).hexdigest()[:12]
    return True, f"云端回读字节一致！长度 {len(ck)} 字符，SHA256 {sha}"


def docker_console(console_win, browser_win, st):
    """Keep left console docked to browser's left edge using pywebview's consistent logical coords."""
    cw = 370
    time.sleep(1.0)
    while not st.stop:
        try:
            bx, by, bh = browser_win.x, browser_win.y, browser_win.height
            if bx < cw:
                browser_win.move(cw, by)
                bx = cw
            if abs(console_win.x - (bx - cw)) > 2 or abs(console_win.y - by) > 2:
                console_win.move(bx - cw, by)
            if abs(console_win.width - cw) > 2 or abs(console_win.height - bh) > 2:
                console_win.resize(cw, bh)
        except Exception:
            pass
        time.sleep(0.3)


def watcher(browser_win, console_win, cfg, st):
    last_pushed_rev = -1
    last_url = ""
    last_seen_hash = ""
    last_attempt_hash = ""
    last_attempt_ts = 0.0
    uploaded_hash = ""
    ui_busy = False

    def push_ui(force=False):
        nonlocal last_pushed_rev, ui_busy
        if ui_busy and not force:
            return
        rev = st.rev
        if not force and rev == last_pushed_rev:
            return
        payload = st.snapshot()
        ui_busy = True
        def _push():
            nonlocal last_pushed_rev, ui_busy
            try:
                console_win.evaluate_js("window.renderConsole && window.renderConsole(" + payload + ")")
                last_pushed_rev = rev
            except Exception as e:
                st.log(f"控制台界面刷新失败: {type(e).__name__}: {str(e)[:80]}", "err")
            finally:
                ui_busy = False
        threading.Thread(target=_push, daemon=True).start()

    st.log("控制台已就绪。请在右侧 QQ 音乐窗口登录（支持扫码）。")
    st.log("提示：已开启记住登录状态，下次打开通常无需重新扫码。")
    push_ui(force=True)

    while not st.stop:
        time.sleep(1.2)
        push_ui()
        if st.stop:
            break

        cur_url, err = safe_call(browser_win.get_current_url, 5, "读取当前网址", st)
        if cur_url and cur_url != last_url:
            last_url = cur_url
            st.log(f"右侧当前页面: {cur_url[:120]}")
            push_ui()

        cookies, cerr = safe_call(browser_win.get_cookies, 10, "读取 Cookie(get_cookies)", st)
        if cerr:
            if cerr != "timeout":
                st.log(f"get_cookies 异常: {cerr}", "err")
            continue
        if not cookies:
            st.set_step("cookie", "running", f"页面尚未返回 Cookie（URL: {(cur_url or '空')[:50]}）")
            continue

        ck = build_cookie_header(cookies)
        if not ck:
            st.set_step("cookie", "running", f"读到 {len(cookies)} 个条目但值为空")
            continue
        st.last_cookie = ck
        st.set_step("cookie", "ok", f"抓到 {len(cookies)} 个条目，合并 {len(ck.split(';'))} 个键，总长 {len(ck)} 字符")

        names = {kv.split("=", 1)[0].strip() for kv in ck.split(";") if "=" in kv}
        has_uin = bool(extract_uin_str(ck)) and "uin" in names
        has_key = ("qm_keyst" in names) or ("qqmusic_key" in names)
        fields = {
            "uin": has_uin,
            "qm_keyst": "qm_keyst" in names,
            "qqmusic_key": "qqmusic_key" in names,
            "wxopenid": "wxopenid" in names,
            "psrf_*": any(n.startswith("psrf_") for n in names),
        }
        st.set_fields(fields)

        ck_hash = hashlib.sha256(ck.encode()).hexdigest()
        if ck_hash != last_seen_hash:
            last_seen_hash = ck_hash
            st.log(f"Cookie 更新（指纹 {ck_hash[:10]}，长度 {len(ck)}）")
            st.log(f"关键字段: uin={'有' if has_uin else '无'}, qm_keyst={'有' if 'qm_keyst' in names else '无'}, "
                   f"qqmusic_key={'有' if 'qqmusic_key' in names else '无'}, wxopenid={'有' if 'wxopenid' in names else '无'}")

        manual = st.force_event.is_set()
        if manual:
            st.force_event.clear()

        if not has_uin:
            st.set_step("fields", "warn", "暂未发现数字 uin，请在右侧完成登录")
            st.set_banner("warn", "等待 QQ 音乐登录完成", "尚未检测到有效 uin，请确认已在右侧扫码并进入 QQ 音乐页面。")
            continue
        if not has_key:
            st.set_step("fields", "warn", "有 uin，暂无 qm_keyst/qqmusic_key（将直接实测取链判断是否可用）")
        else:
            st.set_step("fields", "ok", "已检测到 uin 与音乐密钥")

        if ck_hash == uploaded_hash and not manual:
            st.set_banner("ok", "最新 Cookie 已上传云端并核对一致", expiry_str(ck) + "。开发板下次打开「QQ Fav」自动拉取，现在可关闭窗口。")
            continue

        now = time.time()
        interval = 20 if not has_key else 12
        if not manual and ck_hash == last_attempt_hash and (now - last_attempt_ts) < interval:
            continue
        last_attempt_hash = ck_hash
        last_attempt_ts = now

        st.set_step("vkey", "running", "正在请求取链接口验证登录态与权限…")
        st.set_banner("info", "正在验证 Cookie 可用性…", "调用 QQ 音乐 vkey 接口测试取链，通过后才上传。")
        push_ui(force=True)

        ok, detail = verify_cookie_vkey(ck)
        if not ok:
            st.log("取链预校验未通过：" + detail, "err")
            st.set_step("vkey", "err", detail)
            st.set_banner("err", "Cookie 暂未通过可用性验证", detail)
            continue

        st.log("取链预校验通过：" + detail, "ok")
        st.set_step("vkey", "ok", detail)
        st.set_step("upload", "running", "正在 POST 上传并回读核对…")
        st.set_banner("info", "验证通过，正在上传云端…", "")
        push_ui(force=True)

        try:
            up_ok, up_msg = upload_and_verify_cloud(cfg, ck)
        except Exception as e:
            up_ok, up_msg = False, f"上传/回读异常: {type(e).__name__}: {str(e)[:160]}"

        if not up_ok:
            st.log("云端上传失败：" + up_msg, "err")
            st.set_step("upload", "err", up_msg)
            st.set_banner("err", "上传云端失败", up_msg + "（可点左侧按钮重试）")
        else:
            st.log("云端上传成功：" + up_msg, "ok")
            st.log("开发板无需重刷固件，下次打开 QQ Fav 自动生效。", "ok")
            st.set_step("upload", "ok", up_msg)
            st.set_banner("ok", "Cookie 已成功上传并核对一致", expiry_str(ck) + "。开发板下次打开「QQ Fav」自动拉取，现在可关闭窗口。")
            uploaded_hash = ck_hash
        push_ui(force=True)


def main():
    cfg = load_cloud_cfg()
    st = ConsoleState()
    api = ConsoleApi(st)

    console_win = webview.create_window(
        CONSOLE_TITLE, html=CONSOLE_HTML, js_api=api,
        x=10, y=60, width=370, height=860, resizable=False, min_size=(340, 520),
        background_color="#0f172a",
    )
    browser_win = webview.create_window(
        BROWSER_TITLE, "https://y.qq.com/",
        x=390, y=60, width=1120, height=860, resizable=True, min_size=(800, 560),
    )

    def close_all(*_args):
        if st.stop:
            return
        st.stop = True
        def _kill():
            time.sleep(0.3)
            for w in (console_win, browser_win):
                try:
                    w.destroy()
                except Exception:
                    pass
        threading.Thread(target=_kill, daemon=True).start()

    browser_win.events.closed += close_all
    console_win.events.closed += close_all

    profile_dir = str(pathlib.Path.home() / "AppData" / "Local" / "QQMusicCookieAssistant" / "WebView2Data")

    def bootstrap():
        threading.Thread(target=watcher, args=(browser_win, console_win, cfg, st), daemon=True).start()
        threading.Thread(target=docker_console, args=(console_win, browser_win, st), daemon=True).start()

    webview.start(bootstrap, gui="edgechromium", private_mode=False, storage_path=profile_dir, icon=get_icon_path())


if __name__ == "__main__":
    main()
