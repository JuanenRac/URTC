# =============================================================================
# URTC - tests/test_sign_downgrade_order.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""The tool that signs a downgrade order, with the public development key and throwaway keys: no real key is read."""
from __future__ import annotations

import hashlib
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))

import sign_downgrade_order as tool  # noqa: E402
from image_record import downgrade_order, ed25519, image_sig  # noqa: E402


class SignDowngradeOrderTest(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.image = Path(self.folder.name) / "firmware.bin"
        self.image.write_bytes(bytes(range(256)) * 8)

    def order(self) -> bytes:
        return downgrade_order.decode_file((self.image.parent / "firmware.bin.downgrade").read_text(encoding="ascii"))

    def test_the_order_allows_that_image_on_the_main_board(self):
        self.assertEqual(tool.main([str(self.image), "--flavour", "dev"]), 0)
        public = ed25519.public_key(image_sig.DEV_SEED)
        digest = hashlib.sha256(self.image.read_bytes()).digest()
        self.assertTrue(downgrade_order.allows(self.order(), tool.MAIN_HARDWARE_ID, 5, digest, [public]))

    def test_an_order_for_one_serial_is_for_that_board(self):
        self.assertEqual(tool.main([str(self.image), "--flavour", "dev", "--serial", "0x1234"]), 0)
        public = ed25519.public_key(image_sig.DEV_SEED)
        digest = hashlib.sha256(self.image.read_bytes()).digest()
        self.assertTrue(downgrade_order.allows(self.order(), tool.MAIN_HARDWARE_ID, 0x1234, digest, [public]))
        self.assertFalse(downgrade_order.allows(self.order(), tool.MAIN_HARDWARE_ID, 0x1235, digest, [public]))

    def test_a_key_that_is_not_in_the_table_writes_nothing(self):
        key = Path(self.folder.name) / "other.seed"
        key.write_text(hashlib.sha256(b"urtc host test other image key v1").hexdigest(), encoding="ascii")
        self.assertEqual(tool.main([str(self.image), "--key", str(key)]), 1)
        self.assertFalse((self.image.parent / "firmware.bin.downgrade").exists())

    def test_a_file_that_is_not_a_binary_image_is_refused(self):
        text = Path(self.folder.name) / "firmware.hex"
        text.write_text(":00000001FF\n", encoding="ascii")
        self.assertEqual(tool.main([str(text), "--flavour", "dev"]), 1)


if __name__ == "__main__":
    unittest.main()
