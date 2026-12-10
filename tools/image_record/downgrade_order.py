# =============================================================================
# URTC-COMMON - src/urtc_common/downgrade_order.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""The signed order that lets one image with an older version be installed: host reference of ``firmware_base/urtc_downgrade_order.h``.

[FIRMWARE] The order is 76 bytes, ``target (4) | key id (8) | signature (64)``, sent on ``0x7FD`` in 11 frames between the start and the end of an update.
The signature covers a 64-byte message: ``"URTC-DOWNGRD-V1"`` and a zero, the hardware id, the SHA-256 of the image, the target and the key id. ``target`` is
the serial the board answers with, or 0 for any board of that hardware. The order only lifts the rule of the version; the signed rollback counter still applies.

It travels next to the image as ``<image>.downgrade``: the 76 bytes as 152 hexadecimal digits on one line. A bootloader that predates the signed order
ignores these frames and still wants the fixed four bytes (``MAGIC``) on the same identifier; it says which one it is with a flag of its version answer.

Signing needs a private seed. This module takes it as an argument and never looks for one.
"""
from __future__ import annotations

import hashlib
import struct
from collections.abc import Sequence

from . import ed25519

CAN_ID = 0x7FD
MAGIC = bytes((0xD0, 0x9E, 0x12, 0xAD))   # what a bootloader of the earlier kind takes as the authorisation
DOMAIN = b"URTC-DOWNGRD-V1\x00"
ORDER_SIZE, CHUNKS, CHUNK_BYTES, KEY_ID_SIZE, MESSAGE_SIZE = 76, 11, 7, 8, 64
HEX_DIGITS = ORDER_SIZE * 2
FILE_SUFFIX = ".downgrade"
ANY_BOARD = 0


class OrderError(ValueError):
    """The content is not a downgrade order; the message says why."""


def key_id(public_key: bytes) -> bytes:
    return hashlib.sha512(public_key).digest()[:KEY_ID_SIZE]


def message(hardware_id: int, image_sha256: bytes, target: int, kid: bytes) -> bytes:
    if len(image_sha256) != 32 or len(kid) != KEY_ID_SIZE:
        raise ValueError("wrong length in the signed message")
    return DOMAIN + struct.pack(">I", hardware_id & 0xFFFFFFFF) + image_sha256 + struct.pack(">I", target & 0xFFFFFFFF) + kid


def make_order(seed: bytes, hardware_id: int, image_sha256: bytes, target: int = ANY_BOARD) -> bytes:
    """The 76-byte order for this image. A seed is a secret."""
    kid = key_id(ed25519.public_key(seed))
    return struct.pack(">I", target & 0xFFFFFFFF) + kid + ed25519.sign(seed, message(hardware_id, image_sha256, target, kid))


def allows(order: bytes, hardware_id: int, serial: int, image_sha256: bytes, trusted_keys: Sequence[bytes]) -> bool:
    """What the bootloader decides, with the rules of the C code."""
    if len(order) != ORDER_SIZE:
        return False
    target = struct.unpack(">I", order[:4])[0]
    if target not in (ANY_BOARD, serial):
        return False
    kid = order[4:12]
    key = next((k for k in trusted_keys if key_id(k) == kid), None)
    return key is not None and ed25519.verify(key, message(hardware_id, image_sha256, target, kid), order[12:])


def chunks(order: bytes) -> list[bytes]:
    """The 11 CAN frames (the index and 7 data bytes, the last padded with zeros) of an order."""
    if len(order) != ORDER_SIZE:
        raise OrderError("a downgrade order is 76 bytes")
    padded = order + bytes(CHUNKS * CHUNK_BYTES - ORDER_SIZE)
    return [bytes([i]) + padded[i * CHUNK_BYTES:(i + 1) * CHUNK_BYTES] for i in range(CHUNKS)]


def encode_file(order: bytes) -> str:
    if len(order) != ORDER_SIZE:
        raise OrderError("a downgrade order is 76 bytes")
    return order.hex() + "\n"


def decode_file(text: str) -> bytes:
    body = text.strip()
    if len(body) != HEX_DIGITS or any(c not in "0123456789abcdefABCDEF" for c in body):
        raise OrderError("a downgrade order file is 152 hexadecimal digits on one line")
    return bytes.fromhex(body)
