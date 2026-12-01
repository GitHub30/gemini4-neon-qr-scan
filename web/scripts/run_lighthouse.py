#!/usr/bin/env python3
"""Run Google Lighthouse across NeonQR localized pages (Mobile & Desktop) using a local HTTP server."""

import http.server
import json
import os
import socketserver
import subprocess
import sys
import threading
from pathlib import Path

WEB_DIR = Path(__file__).resolve().parent.parent


class Handler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {
        **http.server.SimpleHTTPRequestHandler.extensions_map,
        ".wasm": "application/wasm",
        ".webmanifest": "application/manifest+json; charset=utf-8",
        ".js": "application/javascript; charset=utf-8",
        ".svg": "image/svg+xml",
    }

    def log_message(self, format, *args):
        pass


def main():
    paths = sys.argv[1:] if len(sys.argv) > 1 else ["/"]
    os.chdir(WEB_DIR)
    socketserver.TCPServer.allow_reuse_address = True
    srv = socketserver.TCPServer(("127.0.0.1", 0), Handler)
    port = srv.server_address[1]
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()

    all_100 = True
    try:
        for url_path in paths:
            for preset in ("mobile", "desktop"):
                cmd = [
                    "lighthouse",
                    f"http://127.0.0.1:{port}{url_path}",
                    "--chrome-flags=--headless=new --no-sandbox --disable-gpu",
                    "--output=json",
                    "--quiet",
                ]
                if preset == "desktop":
                    cmd.append("--preset=desktop")
                p = subprocess.run(cmd, capture_output=True, text=True, check=True)
                rep = json.loads(p.stdout)
                cats = rep["categories"]
                scores = {k: round(v["score"] * 100) for k, v in cats.items()}
                summary = " | ".join(f"{k}={s}" for k, s in scores.items())
                print(f"[{url_path:4s} {preset:7s}] {summary}", flush=True)
                for k, v in cats.items():
                    if round(v["score"] * 100) < 100:
                        all_100 = False
                        print(f"  -- Non-100 audits in {k}:")
                        for ref in v["auditRefs"]:
                            a = rep["audits"].get(ref["id"])
                            if a and ref.get("weight", 0) > 0 and a["score"] is not None and a["score"] < 1:
                                aid = a["id"]
                                atitle = a["title"]
                                aval = a.get("displayValue", "")
                                print(f"     [{aid}] score={a['score']} title={atitle} val={aval}")
                                items = (a.get("details") or {}).get("items") or []
                                if items:
                                    print("       sample:", json.dumps(items[:2], ensure_ascii=False)[:400])
    finally:
        srv.shutdown()

    if not all_100:
        sys.exit(2)


if __name__ == "__main__":
    main()
