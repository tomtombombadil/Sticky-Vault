#!/usr/bin/env python3
"""Assemble the web flasher site (GitHub Pages) from web/ and a built firmware.

Usage: make_site.py --bin <sticky-vault-factory.bin> --version <x.y.z> --out <dir>
"""
import argparse
import json
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--version", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    out = Path(args.out)
    if out.exists():
        shutil.rmtree(out)
    (out / "firmware").mkdir(parents=True)
    shutil.copy(args.bin, out / "firmware" / "sticky-vault-factory.bin")

    html = (ROOT / "web" / "index.html").read_text(encoding="utf-8")
    (out / "index.html").write_text(html.replace("__VERSION__", args.version), encoding="utf-8")

    manifest = {
        "name": "Sticky Vault",
        "version": args.version,
        "new_install_prompt_erase": True,
        "builds": [{
            "chipFamily": "ESP32-S3",
            "parts": [{"path": "firmware/sticky-vault-factory.bin", "offset": 0}],
        }],
    }
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print(f"site for v{args.version} in {out}")


if __name__ == "__main__":
    main()
