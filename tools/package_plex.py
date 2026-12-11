#!/usr/bin/env python3
"""Collect the two native PS5 builds and metadata for a local FruitBasket install."""
import argparse
import hashlib
import json
import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def elf(path):
    data = path.read_bytes()
    if len(data) < 64 or data[:6] != b"\x7fELF\x02\x01" or int.from_bytes(data[18:20], "little") != 62:
        raise ValueError(f"Not a little-endian x86-64 ELF: {path}")
    return data


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--radio", type=Path, default=ROOT / "fruityfish.elf")
    parser.add_argument("--phone-dir", type=Path, default=ROOT / "phone" / "build")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    radio = elf(args.radio)
    phone = elf(args.phone_dir / "fruityfish-phone.elf")
    phone_meta = json.loads((args.phone_dir / "app.json").read_text(encoding="utf-8"))
    if phone_meta.get("slug") != "fruityfish" or phone_meta.get("fruitbasket") != "0.1":
        raise ValueError("Build the fruityfish phone app with the FruitBasket v0.1 SDK first")
    if "Plex" not in phone_meta.get("description", ""):
        raise ValueError("Phone build still contains the upstream Jellyfin metadata; rebuild it")
    depends = phone_meta.get("depends", [])
    if isinstance(depends, list):
        phone_meta["depends"] = ", ".join(depends)
    if "fruityfish_radio" not in phone_meta.get("depends", "").split(", "):
        raise ValueError("Phone package must depend on fruityfish_radio")
    phone_meta.update(size=len(phone), sha256=sha(phone))
    radio_version = re.search(r'#define APP_VERSION "([^"]+)"',
                              (ROOT / "src/config.h").read_text(encoding="utf-8")).group(1)
    radio_meta = {
        "name": "Plexify radio",
        "slug": "fruityfish_radio",
        "version": radio_version,
        "description": "Your Plex music on the GTA VI car radio",
        "kind": "payload",
        "start": "game",
        "stop": "clean",
        "running": "udp 9118",
        "size": len(radio),
        "sha256": sha(radio),
    }
    files = {
        "fruityfish.elf": radio,
        "fruityfish-phone.elf": phone,
        "app.json": (json.dumps(phone_meta, indent=2) + "\n").encode(),
        "fruityfish-radio-app.json": (json.dumps(radio_meta, indent=2) + "\n").encode(),
        "plex.txt.example": (ROOT / "plex.txt.example").read_bytes(),
        "PLEX_SETUP.md": (ROOT / "PLEX_SETUP.md").read_bytes(),
        "LICENSE": (ROOT / "LICENSE").read_bytes(),
    }
    provenance = ROOT / "BUILD_INFO.txt"
    if provenance.is_file():
        files["BUILD_INFO.txt"] = provenance.read_bytes()
    icon_path = args.phone_dir / "icon.bc7"
    if icon_path.is_file():
        icon = icon_path.read_bytes()
        if len(icon) != 16384:
            raise ValueError("FruitBasket list icon must be 128x128 BC7 (16384 bytes)")
        files["icon.bc7"] = icon
    args.output.mkdir(parents=True, exist_ok=True)
    for name, data in files.items():
        (args.output / name).write_bytes(data)
    checksums = "".join(f"{sha(data)}  {name}\n" for name, data in sorted(files.items()))
    (args.output / "SHA256SUMS").write_text(checksums, encoding="ascii")
    installer = args.phone_dir / "install-fruityfish-phone.elf"
    if installer.is_file():
        print("Phone self-installer exists but is intentionally excluded; this bundle uses FTP replacement.")
    print(f"Packaged {len(files)} files plus SHA256SUMS in {args.output.resolve()}")


if __name__ == "__main__":
    main()
