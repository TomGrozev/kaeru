#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: 2026 Tom Grozev <1491414+TomGrozev@users.noreply.github.com>
# SPDX-License-Identifier: AGPL-3.0-or-later
#
"""Write the payload recipe patch.py needs, without a stock LK image.

patch.py reads the constants below from the defconfig and the LK layout from
the stock image.  A payload-only build ships the compiled payloads plus this
recipe, so the image builder can recreate the same image on the machine that
holds the stock LK.
"""

import json
import sys
from pathlib import Path

# patch.py refuses a config without these three, and lidar's injection
# placement depends on the signature size.
REQUIRED = ("BOOTLOADER_BASE", "BOOTLOADER_SIZE", "PLATFORM_INIT_CALLER")


def read_config(path: Path) -> dict:
    config = {}
    for line in path.read_text().splitlines():
        if line.startswith("CONFIG_"):
            key, value = line.strip().split("=", 1)
            config[key[len("CONFIG_"):]] = value.strip('"')
    return config


def to_int(value: str) -> int:
    return int(value, 16) if value.startswith("0x") else int(value)


def build_recipe(config: dict, device: str) -> dict:
    missing = [key for key in REQUIRED if not config.get(key)]
    if missing:
        raise SystemExit("ERROR: config has no %s" % ", ".join(missing))

    signature = config.get("LK_SIGNATURE_SIZE") or "0"
    return {
        "schema": "kaeru-payload-recipe-v1",
        "device": device,
        "bootloader": {
            "base": to_int(config["BOOTLOADER_BASE"]),
            "size": to_int(config["BOOTLOADER_SIZE"]),
            "signature_size": to_int(signature),
            "platform_init_caller": to_int(config["PLATFORM_INIT_CALLER"]),
            # patch.py appends kaeru as a 16-byte-aligned extended
            # sub-partition; the preloader rounds the image size up.
            "kaeru_partition_alignment": 16,
            "partition_name": config.get(
                "BOOTLOADER_PARTITION_NAME", "expdb"),
            "force_inject_addr": (
                to_int(config["FORCE_INJECT_ADDR"])
                if config.get("FORCE_INJECT_ADDR") else None),
            "cert_bypass": config.get("CERT_BYPASS") == "y",
            "lk_part_header_name": config.get("LK_PART_HDR_NAME") or None,
        },
    }


def main(argv: list[str]) -> int:
    if len(argv) != 4:
        print("usage: make_recipe.py <defconfig> <device> <output.json>",
              file=sys.stderr)
        return 2
    config_path, device, output_path = Path(argv[1]), argv[2], Path(argv[3])
    if not config_path.is_file():
        print("ERROR: %s not found" % config_path, file=sys.stderr)
        return 1
    recipe = build_recipe(read_config(config_path), device)
    output_path.write_text(json.dumps(recipe, indent=2, sort_keys=True) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
