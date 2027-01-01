#!/usr/bin/env python3
"""Assemble the web flasher site (GitHub Pages) from web/ and a built firmware.

Usage: make_site.py --bin <sticky-vault-factory.bin> --flash-args <build/flash_args>
                    --version <x.y.z> --out <dir>

The flasher writes the separate pieces from flash_args (bootloader, partition
table, OTA data, app), never the merged factory image: merge_bin fills the
gaps between pieces with 0xFF, and the gap at 0x9000 is the NVS partition, so
flashing the merged image would wipe the PIN set-up, the device key,
Bluetooth pairings and settings on every update (Tom, 2026-12-16: a reflash
must keep the PIN).
"""
import argparse
import hashlib
import io
import json
import re
import shutil
import tarfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


# The browser flasher, served from our own site instead of a CDN: whoever
# controls that code controls what gets flashed. The exact package, checked
# against its SHA-256. To update: change both after looking at the new one.
FLASHER_URL = "https://registry.npmjs.org/esp-web-tools/-/esp-web-tools-10.4.0.tgz"
FLASHER_SHA256 = "f18da75335d2f0dca044c4bb052848c0696e7b03cc23d61d8530dd6eba0a9008"


def add_flasher(out):
    data = urllib.request.urlopen(FLASHER_URL, timeout=60).read()
    if hashlib.sha256(data).hexdigest() != FLASHER_SHA256:
        raise SystemExit("esp-web-tools is not the package we checked: not publishing")
    out.mkdir()
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        for m in tar.getmembers():
            folder, _, name = m.name.rpartition("/")
            if m.isfile() and (folder == "package/dist/web" or m.name == "package/LICENSE"):
                (out / name).write_bytes(tar.extractfile(m).read())
    if not (out / "install-button.js").exists():
        raise SystemExit("esp-web-tools has no install-button.js")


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
    ap.add_argument("--flash-args", required=True)
    ap.add_argument("--version", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    out = Path(args.out)
    if out.exists():
        shutil.rmtree(out)
    (out / "firmware").mkdir(parents=True)
    shutil.copy(args.bin, out / "firmware" / "sticky-vault-factory.bin")

    # "0x20000 sticky_vault.bin" lines, paths relative to flash_args.
    fa = Path(args.flash_args)
    parts = []
    for line in fa.read_text(encoding="utf-8").splitlines():
        bits = line.split()
        if len(bits) == 2 and bits[0].startswith("0x"):
            src = fa.parent / bits[1]
            name = Path(bits[1]).name
            shutil.copy(src, out / "firmware" / name)
            parts.append({"path": "firmware/" + name, "offset": int(bits[0], 16)})
    parts.sort(key=lambda p: p["offset"])
    nvs_start, nvs_end = 0x9000, 0x1A000  # nvs + nvs_keys + phy_init (partitions.csv)
    for p in parts:
        size = (out / p["path"]).stat().st_size
        if p["offset"] < nvs_end and p["offset"] + size > nvs_start:
            raise SystemExit(f"{p['path']} would overwrite NVS")
    if not any(p["offset"] == 0 for p in parts) or len(parts) < 3:
        raise SystemExit("flash_args is missing pieces")

    add_flasher(out / "esp-web-tools")

    html = (ROOT / "web" / "index.html").read_text(encoding="utf-8")
    (out / "index.html").write_text(html.replace("__VERSION__", args.version)
                                       .replace("__SAMPLE_MACROS__", macro_defaults()), encoding="utf-8")

    shutil.copy(ROOT / "web" / "keytest.html", out / "keytest.html")

    manifest = {
        "name": "Sticky Vault",
        "version": args.version,
        # MUST be True. ESP Web Tools erases the WHOLE flash (NVS: PIN set-up,
        # pairings, settings) on an "Install" unless it asks - and it only
        # skips that for firmware it recognises over Improv Serial, which the
        # Sticky doesn't speak. True = an "Erase device" box, unticked.
        # (v0.15.1 set False thinking it meant "no erase"; Tom's PIN was
        # still asked for after flashing v0.17.0.)
        "new_install_prompt_erase": True,
        "builds": [{
            "chipFamily": "ESP32-S3",
            "parts": parts,
        }],
    }
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print(f"site for v{args.version} in {out}")


if __name__ == "__main__":
    main()
