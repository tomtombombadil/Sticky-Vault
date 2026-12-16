#!/usr/bin/env python3
"""Assemble the web flasher site (GitHub Pages) from web/ and a built firmware.

Usage: make_site.py --bin <sticky-vault-factory.bin> --version <x.y.z> --out <dir>
"""
import argparse
import json
import re
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def macro_defaults():
    """The firmware's built-in macros (components/ble/macro.c) as a JS string,
    so the web page's samples always match what the Sticky uses."""
    src = (ROOT / "components" / "ble" / "macro.c").read_text(encoding="utf-8")
    body = re.search(r"const char macro_defaults\[\] =(.*?);\n", src, re.S).group(1)
    text = "".join(json.loads(m) for m in re.findall(r'"(?:[^"\\]|\\.)*"', body))
    return json.dumps(text)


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
    (out / "index.html").write_text(html.replace("__VERSION__", args.version)
                                       .replace("__SAMPLE_MACROS__", macro_defaults()), encoding="utf-8")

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
