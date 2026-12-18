# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
"""tools/image_trust.py: the public trust-table source is well formed, its table has the documented bytes, and a binary is checked against it."""
import copy
import importlib.util
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
_spec = importlib.util.spec_from_file_location("urtc_image_trust", ROOT / "tools" / "image_trust.py")
trust = importlib.util.module_from_spec(_spec)
sys.modules["urtc_image_trust"] = trust
_spec.loader.exec_module(trust)

DOC = trust.load()


class TrustFileTests(unittest.TestCase):
    def test_the_file_is_valid_and_holds_no_private_material(self):
        trust.validate(DOC)
        raw = (ROOT / "keys" / "image_trust.json").read_text(encoding="utf-8")
        for word in ("BEGIN PRIVATE", "BEGIN OPENSSH", '"seed"'):
            self.assertNotIn(word, raw)

    def test_the_dev_table_has_the_documented_layout(self):
        data = trust.table_bytes(DOC, "dev")
        self.assertEqual(len(data), 56)
        self.assertEqual(data[:8], b"TKEY\x01\x01\x00\x00")
        self.assertEqual(data[8:16].hex(), DOC["flavours"]["dev"]["keys"][0]["key_id"])
        self.assertEqual(data[48], 1)

    def test_the_release_table_cannot_be_built_until_a_key_is_provisioned(self):
        if not DOC["flavours"]["release"]["keys"]:
            with self.assertRaises(trust.TrustFileError):
                trust.table_bytes(DOC, "release")

    def test_a_release_without_a_key_holds_the_closed_table_and_never_the_development_key(self):
        closed = trust.closed_table()
        self.assertEqual(closed[:8], bytes([0x54, 0x4B, 0x45, 0x59, 1, 0, 0, 0]))      # "TKEY", schema 1, no keys, no flags
        self.assertEqual(len(closed), 12)
        release = DOC["flavours"]["release"]["keys"]
        dev_public = DOC["flavours"]["dev"]["keys"][0]["public"]
        self.assertNotIn(dev_public, [e["public"] for e in release])
        if not release:
            self.assertEqual(trust.bootloader_table(DOC, "release"), closed)
            offset = int(DOC["targets"]["master"]["table_offset"], 16)
            self.assertIsNone(trust.check_binary(DOC, bytes(offset) + closed + bytes(50), "master", "release"))
            self.assertIsNotNone(trust.check_binary(DOC, bytes(offset) + trust.table_bytes(DOC, "dev"), "master", "release"))

    def test_the_generated_headers_of_the_bootloader_match_the_public_file(self):
        for flavour in ("dev", "release"):
            path = trust.header_path("master", flavour)
            self.assertEqual(path.read_bytes().decode("utf-8").splitlines(), trust.header_text(DOC, flavour).splitlines(), path.name)
        text = trust.header_text(DOC, "dev")
        self.assertIn(f"URTC_TRUST_TABLE_SIZE {len(trust.table_bytes(DOC, 'dev'))}u", text)
        self.assertIn("URTC_TRUST_MIN_COUNTER 0UL", text)      # a bench bootloader has no floor
        self.assertIn(f"URTC_TRUST_MIN_COUNTER {DOC['min_counter']}UL", trust.header_text(DOC, "release"))

    def test_the_rollback_floors_keep_up_with_the_released_counters(self):
        ledger = trust.load(trust.LEDGER_FILE)
        self.assertEqual(trust.floor_problems(DOC, ledger), [])

    def test_a_floor_left_behind_or_set_above_the_releases_is_reported(self):
        ledger = {"counters": [{"image": "MAIN", "version": "1.0.0", "counter": 8}, {"image": "SLAVE", "version": "1.0.0", "counter": 4}]}
        doc = dict(copy.deepcopy(DOC), min_counter=0, slave_min_counter=4, rollback_floor_margin=0)
        self.assertEqual(len(trust.floor_problems(doc, ledger)), 1)
        self.assertIn("min_counter is 0", trust.floor_problems(doc, ledger)[0])
        doc.update(min_counter=6, rollback_floor_margin=2)      # two releases may be given back
        self.assertEqual(trust.floor_problems(doc, ledger), [])
        doc.update(min_counter=9)                               # the newest release itself would be refused
        self.assertIn("above 8", trust.floor_problems(doc, ledger)[0])

    def test_the_slave_floor_reaches_the_compiler_only_in_an_official_build(self):
        sys.path.insert(0, str(ROOT))
        import firmware_signing  # noqa: PLC0415
        self.assertEqual(firmware_signing.slave_floor_cflags({}), "")
        self.assertEqual(firmware_signing.slave_floor_cflags({"URTC_RELEASE": "1"}), f"-DURTC_SLAVE_COUNTER_FLOOR={DOC['slave_min_counter']}UL")
        for script, flag in (("build_firmware.sh", 'compile_dir "$SRC" "$OUT" "$SLAVE_FLOOR_FLAGS"'), ("build_firmware.bat", "%CFLAGS% !SLAVE_FLOOR_FLAGS!")):
            self.assertIn(flag, (ROOT / script).read_text(encoding="utf-8"), script)
        header = (ROOT / "src" / "F303-slave" / "boot" / "slaveboot_common.h").read_text(encoding="utf-8")
        self.assertIn("#ifndef URTC_SLAVE_COUNTER_FLOOR", header)

    def test_a_wrong_key_id_or_a_weaker_default_policy_is_refused(self):
        bad = copy.deepcopy(DOC)
        bad["flavours"]["dev"]["keys"][0]["key_id"] = "00" * 8
        with self.assertRaises(trust.TrustFileError):
            trust.validate(bad)
        bad = copy.deepcopy(DOC)
        bad["default_policy"] = "either"
        with self.assertRaises(trust.TrustFileError):
            trust.validate(bad)

    def test_the_binary_check_finds_the_table_at_the_offset_and_notices_any_change(self):
        offset = int(DOC["targets"]["master"]["table_offset"], 16)
        table = trust.table_bytes(DOC, "dev")
        binary = bytes(offset) + table + bytes(100)
        self.assertIsNone(trust.check_binary(DOC, binary, "master", "dev"))
        for index in range(len(table)):
            changed = bytearray(binary)
            changed[offset + index] ^= 1
            self.assertIsNotNone(trust.check_binary(DOC, bytes(changed), "master", "dev"), index)
        self.assertIsNotNone(trust.check_binary(DOC, bytes(offset + 200), "master", "dev"))

    def test_the_layout_agrees_with_the_shared_reference_when_it_is_next_to_this_repository(self):
        common = ROOT.parent / "URTC-COMMON" / "src"
        if not (common / "urtc_common" / "image_sig.py").is_file():
            self.skipTest("URTC-COMMON is not checked out next to this repository")
        sys.path.insert(0, str(common))
        from urtc_common import image_sig as ref  # noqa: PLC0415
        keys = [(bytes.fromhex(e["public"]), trust.STATES[e["state"]]) for e in DOC["flavours"]["dev"]["keys"]]
        self.assertEqual(trust.table_bytes(DOC, "dev"), ref.pack_table(keys))
        self.assertEqual(ref.public_of(ref.DEV_SEED).hex(), DOC["flavours"]["dev"]["keys"][0]["public"])


if __name__ == "__main__":
    unittest.main()
