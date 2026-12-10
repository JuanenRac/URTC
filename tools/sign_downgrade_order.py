#!/usr/bin/env python3
# =============================================================================
# URTC - tools/sign_downgrade_order.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Signs the order that lets the bootloader of the main board install one image with an older version: writes ``<image>.downgrade`` next to the image.

    python tools/sign_downgrade_order.py URTC_MAIN_FIRMWARE_v0.5.2.bin
    python tools/sign_downgrade_order.py image.bin --serial 0x1234ABCD     # for the board that answers with this serial, and no other
    python tools/sign_downgrade_order.py image.bin --flavour dev           # a bench bootloader (its key is public)

The order names that image (its SHA-256) and the main board; the image still needs its own signature record (``.imgsig``) with a counter that is not lower
than the installed one. The flasher sends the order when the downgrade is allowed.

The image-signing seed (64 hexadecimal digits) is read from ``--key``, else the file named by URTC_IMAGE_KEY, else ~/.urtc-keys/urtc_image_ed25519.seed. It
is never printed. Its public key must be in the table of the flavour (``release`` by default), or nothing is written.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import image_trust  # noqa: E402
from image_record import downgrade_order, ed25519, image_sig  # noqa: E402

MAIN_HARDWARE_ID = 0x0303CC01
APP_MAX_SIZE = 112 * 1024


class SignError(Exception):
    """Why nothing was written."""


def read_seed(path: Path) -> bytes:
    try:
        seed = bytes.fromhex(path.read_text(encoding="ascii").strip())
    except (OSError, ValueError):
        raise SignError(f"the image-signing seed could not be read from {path} (64 hexadecimal digits expected)") from None
    if len(seed) != 32:
        raise SignError(f"the image-signing seed in {path} must be 64 hexadecimal digits")
    return seed


def seed_for(flavour: str, key: str | None) -> bytes:
    if key:
        return read_seed(Path(key))
    if flavour == "dev":
        return image_sig.DEV_SEED
    return read_seed(Path(os.environ.get("URTC_IMAGE_KEY") or Path.home() / ".urtc-keys" / "urtc_image_ed25519.seed"))


def order_for(image: bytes, seed: bytes, flavour: str, serial: int) -> bytes:
    if not 0 < len(image) <= APP_MAX_SIZE:
        raise SignError(f"the image must be 1 to {APP_MAX_SIZE} bytes")
    if not 0 <= serial <= 0xFFFFFFFF:
        raise SignError("a serial is a number of 32 bits")
    public = ed25519.public_key(seed).hex()
    trusted = [entry["public"].lower() for entry in image_trust.load()["flavours"][flavour]["keys"]]
    if public not in trusted:
        raise SignError(f"this key is not in the {flavour} table of keys/image_trust.json: a bootloader would refuse the order")
    return downgrade_order.make_order(seed, MAIN_HARDWARE_ID, hashlib.sha256(image).digest(), serial)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("image", help="the application image (.bin) of the main board that is to be installed")
    parser.add_argument("--serial", type=lambda text: int(text, 0), default=downgrade_order.ANY_BOARD, help="only the board with this serial (default: any board)")
    parser.add_argument("--flavour", choices=("release", "dev"), default="release", help="the table of the bootloader that will read the order")
    parser.add_argument("--key", help="file with the seed (64 hexadecimal digits)")
    args = parser.parse_args(argv)
    image = Path(args.image)
    try:
        if image.suffix.lower() != ".bin":
            raise SignError("give the .bin file: the order names the bytes that are installed")
        try:
            data = image.read_bytes()
        except OSError as exc:
            raise SignError(f"cannot read {image}: {exc}") from None
        order = order_for(data, seed_for(args.flavour, args.key), args.flavour, args.serial)
    except SignError as exc:
        print(f"DOWNGRADE_ORDER=FAIL {exc}", file=sys.stderr)
        return 1
    out = image.with_name(image.name + downgrade_order.FILE_SUFFIX)
    out.write_text(downgrade_order.encode_file(order), encoding="ascii", newline="\n")
    board = "any board" if args.serial == downgrade_order.ANY_BOARD else f"the board with serial 0x{args.serial:08X}"
    print(f"DOWNGRADE_ORDER=PASS wrote {out.name} for {board}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
