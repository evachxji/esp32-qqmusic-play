"""Idempotently deploy qq-cookie-store CloudBase HTTP Web function + isolated HTTPS route.
Uses SCF/TCB SDK call_json (passes Stamp verbatim, unlike tccli --cli-input-json).
Only touches function qq-cookie-store and route /qq-cookie on the default app.tcloudbase.com domain.
"""
import base64
import io
import json
import os
import pathlib
import secrets
import time
import zipfile

from tencentcloud.common import credential
from tencentcloud.common.profile.client_profile import ClientProfile
from tencentcloud.common.profile.http_profile import HttpProfile
from tencentcloud.scf.v20180416.scf_client import ScfClient
from tencentcloud.tcb.v20180608.tcb_client import TcbClient

REGION = "ap-shanghai"
ENV_ID = "yc-d6gh2jlwd56a5e0b7"
DOMAIN = "yc-d6gh2jlwd56a5e0b7-1257727321.ap-shanghai.app.tcloudbase.com"
FN_NAME = "qq-cookie-store"
ROUTE_PATH = "/qq-cookie"
ROOT = pathlib.Path(__file__).resolve().parents[1]
CONF_FILE = ROOT / "scripts" / "cookie_cloud_config.json"


def _load_tcred():
    return json.loads(pathlib.Path.home().joinpath(".tccli/default.credential").read_text(encoding="utf-8"))


def raw_scf(action, params):
    tc = _load_tcred()
    cred = credential.Credential(tc["secretId"], tc["secretKey"])
    hp = HttpProfile(); hp.reqMethod = "POST"; hp.reqTimeout = 180
    cp = ClientProfile(); cp.httpProfile = hp
    client = ScfClient(cred, REGION, cp)
    r = client.call_json(action, params)
    return r.get("Response", r) if isinstance(r, dict) else r


def raw_tcb(action, params):
    tc = _load_tcred()
    cred = credential.Credential(tc["secretId"], tc["secretKey"])
    hp = HttpProfile(); hp.reqMethod = "POST"; hp.reqTimeout = 120
    cp = ClientProfile(); cp.httpProfile = hp
    client = TcbClient(cred, REGION, cp)
    r = client.call_json(action, params)
    return r.get("Response", r) if isinstance(r, dict) else r


def make_zip_b64():
    base = ROOT / "cloud" / "qq_cookie_store"
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for fname in ("index.js", "package.json"):
            info = zipfile.ZipInfo.from_file(str(base / fname), fname)
            info.external_attr = (0o100644) << 16
            info.create_system = 3
            z.writestr(info, (base / fname).read_bytes().replace(b"\r\n", b"\n"))
        boot = b'#!/bin/bash\ncd "$(dirname "$0")" || exit 1\nexport PORT=9000\nexec node index.js\n'
        binfo = zipfile.ZipInfo("scf_bootstrap")
        binfo.external_attr = (0o100755) << 16
        binfo.create_system = 3
        z.writestr(binfo, boot)
    return base64.b64encode(buf.getvalue()).decode("ascii")


def wait_active(label):
    for i in range(90):
        st = raw_scf("GetFunction", {"FunctionName": FN_NAME, "Namespace": ENV_ID})
        st = st.get("Response", st) if isinstance(st, dict) else st
        status = st.get("Status")
        if i % 3 == 0 or status == "Active":
            print(f"[{label}] poll {i}: Status={status}", flush=True)
        if status == "Active":
            return st
        if "Failed" in str(status) or st.get("CodeError"):
            raise SystemExit(f"Deploy failed: {st.get('CodeError')} {st.get('StatusReasons')}")
        time.sleep(3)
    raise SystemExit("wait_active timeout")


def main():
    cfg = json.loads(CONF_FILE.read_text(encoding="utf-8")) if CONF_FILE.exists() else {}
    cfg.setdefault("upload_token", secrets.token_hex(24))
    cfg.setdefault("read_token", secrets.token_hex(24))
    cfg["url_base"] = f"https://{DOMAIN}{ROUTE_PATH}"
    CONF_FILE.write_text(json.dumps(cfg, indent=2, ensure_ascii=False), encoding="utf-8")

    env = {"Variables": [
        {"Key": "COOKIE_UPLOAD_TOKEN", "Value": cfg["upload_token"]},
        {"Key": "COOKIE_READ_TOKEN", "Value": cfg["read_token"]},
    ]}

    try:
        raw_scf("GetFunction", {"FunctionName": FN_NAME, "Namespace": ENV_ID})
        exists = True
    except Exception:
        exists = False

    if not exists:
        raw_scf("CreateFunction", {
            "FunctionName": FN_NAME, "Namespace": ENV_ID, "Runtime": "Nodejs20.19",
            "Type": "HTTP", "Stamp": "MINI_QCBASE", "Role": "TCB_QcsRole",
            "MemorySize": 128, "Timeout": 15, "InstallDependency": "TRUE",
            "Description": "Store and serve latest QQ Music cookie over HTTPS (authorized personal use)",
            "Code": {"ZipFile": make_zip_b64()},
            "Environment": env,
        })
        print("CreateFunction issued", flush=True)
        wait_active("create")
    else:
        raw_scf("UpdateFunctionCode", {
            "FunctionName": FN_NAME, "Namespace": ENV_ID, "ZipFile": make_zip_b64(),
            "InstallDependency": "TRUE",
        })
        wait_active("code")
        raw_scf("UpdateFunctionConfiguration", {
            "FunctionName": FN_NAME, "Namespace": ENV_ID, "MemorySize": 128, "Timeout": 15, "Environment": env,
        })
        wait_active("config")
        print("Updated existing SCF function and Active", flush=True)

    cur = raw_tcb("DescribeHTTPServiceRoute", {"EnvId": ENV_ID})
    doms = [d for d in (cur.get("Domains") or []) if d.get("Domain") == DOMAIN]
    existing_routes = (doms[0].get("Routes") or []) if doms else []
    for rt in existing_routes:
        assert rt.get("Path") == ROUTE_PATH, f"Unexpected route on default domain: {rt.get('Path')} - aborting to avoid touching it"

    domain_param = {
        "Domain": DOMAIN, "AccessType": "DIRECT", "Protocol": "HTTP_AND_HTTPS", "Enable": True,
        "Routes": [{
            "Path": ROUTE_PATH, "UpstreamResourceType": "WEB_SCF", "UpstreamResourceName": FN_NAME,
            "EnableSafeDomain": False, "EnableAuth": False, "EnablePathTransmission": True, "Enable": True,
        }],
    }
    if existing_routes:
        raw_tcb("ModifyHTTPServiceRoute", {"EnvId": ENV_ID, "Domain": domain_param})
        print("ModifyHTTPServiceRoute issued (route already existed)", flush=True)
    else:
        try:
            raw_tcb("CreateHTTPServiceRoute", {"EnvId": ENV_ID, "Domain": domain_param})
            print("CreateHTTPServiceRoute issued", flush=True)
        except Exception as e:
            msg = str(e)
            if "Exist" in msg or "已存在" in msg or "occupied" in msg.lower():
                raw_tcb("ModifyHTTPServiceRoute", {"EnvId": ENV_ID, "Domain": domain_param})
                print("ModifyHTTPServiceRoute fallback issued", flush=True)
            else:
                raise

    for i in range(20):
        info = raw_tcb("DescribeHTTPServiceRoute", {"EnvId": ENV_ID})
        mine = next((d for d in (info.get("Domains") or []) if d.get("Domain") == DOMAIN), None)
        rts = (mine.get("Routes") or []) if mine else []
        if any(r.get("Path") == ROUTE_PATH for r in rts) and (not mine or mine.get("Status") == "SUCCESS"):
            print("Route active:", cfg["url_base"], flush=True)
            break
        time.sleep(3)
    (ROOT / "main" / "cookie_cloud_config.h").write_text(
        f'#pragma once\n#define QQ_COOKIE_CLOUD_URL "{cfg["url_base"]}"\n#define QQ_COOKIE_CLOUD_READ_TOKEN "{cfg["read_token"]}"\n',
        encoding="utf-8")
    print("DEPLOY_OK", flush=True)


if __name__ == "__main__":
    main()
