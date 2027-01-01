# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
"""The model of the expansion slave's bootloader (tools/slave_bootloader_twin.py): its scenarios, and the checks that hold it to the C it was written from.

A model that drifts from the source is worse than none, so the numbers it repeats (layout, registers, status codes, versions, timeouts) are read back from the C
files here, and so are the four properties of the code as built that the model reproduces: when one of those lines changes, the model has to change with it.
"""
import importlib.util
import re
import struct
import sys
import unittest
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
_spec = importlib.util.spec_from_file_location("slave_bootloader_twin", ROOT / "tools" / "slave_bootloader_twin.py")
twin = importlib.util.module_from_spec(_spec)
sys.modules["slave_bootloader_twin"] = twin
_spec.loader.exec_module(twin)

BOOT = ROOT / "src" / "F303-slave" / "boot"
COMMON = ROOT / "src" / "common"


def text(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def defines(path: Path) -> dict[str, int]:
    values: dict[str, int] = {}
    for name, expression in re.findall(r"#define[ \t]+([A-Z0-9_]+)[ \t]+\(?([0-9A-Fa-fxuUlL*() ]+?)\)?[ \t]*(?:/[/*].*)?$", text(path), re.M):
        try:
            values[name] = eval(re.sub(r"(?<=[0-9A-Fa-f])[uUlL]+\b", "", expression), {"__builtins__": {}})   # noqa: S307 - digits and * from our own headers
        except Exception:    # a macro that is not a plain number
            continue
    return values


class SourceTests(unittest.TestCase):
    def test_the_layout_is_the_one_of_the_header(self):
        layout = defines(COMMON / "urtc_flash_layout.h")
        self.assertEqual(twin.BOOTLOADER_SIZE, layout["URTC_SLAVE_BOOTLOADER_SIZE"])
        self.assertEqual(twin.METADATA_ADDR, layout["URTC_SLAVE_METADATA_ADDR"])
        self.assertEqual(twin.MAIN_APP_ADDR, layout["URTC_SLAVE_MAIN_APP_ADDR"])
        self.assertEqual(twin.BACKUP_APP_ADDR, layout["URTC_SLAVE_BACKUP_APP_ADDR"])
        self.assertEqual(twin.APP_MAX_SIZE, layout["URTC_SLAVE_APP_MAX_SIZE"])
        self.assertEqual(twin.BACKUP_APP_ADDR + twin.APP_MAX_SIZE, twin.FLASH_BASE + twin.FLASH_SIZE)      # the backup slot ends where the 128 KB of the chip end

    def test_the_registers_status_codes_and_reasons_are_the_ones_of_the_specification(self):
        ids = defines(COMMON / "urtc_can_ids.h")
        pairs = {
            "URTC_SLAVE_BOOT_REG_STATUS": twin.REG_STATUS, "URTC_SLAVE_BOOT_REG_START_UPDATE": twin.REG_START_UPDATE,
            "URTC_SLAVE_BOOT_REG_DIGEST_EXPECTED": twin.REG_DIGEST_EXPECTED, "URTC_SLAVE_BOOT_REG_DATA": twin.REG_DATA,
            "URTC_SLAVE_BOOT_REG_END_UPDATE": twin.REG_END_UPDATE, "URTC_SLAVE_BOOT_REG_PROGRESS": twin.REG_PROGRESS,
            "URTC_SLAVE_BOOT_REG_QUERY_VERSION": twin.REG_QUERY_VERSION, "URTC_SLAVE_BOOT_REG_VERIFY_FAIL_REASON": twin.REG_VERIFY_FAIL_REASON,
            "URTC_SLAVE_BOOT_REG_QUERY_VERSION_EXT": twin.REG_QUERY_VERSION_EXT, "URTC_SLAVE_BOOT_REG_CHALLENGE": twin.REG_CHALLENGE,
            "URTC_SLAVE_BOOT_REG_CONFIRM": twin.REG_CONFIRM, "URTC_SLAVE_BOOT_REG_COUNTER_FLOOR": twin.REG_COUNTER_FLOOR,
            "URTC_SLAVE_BOOT_REG_RECORD_COUNTER": twin.REG_RECORD_COUNTER, "URTC_SLAVE_VERSION_EXT_MARKER": twin.VERSION_EXT_MARKER,
            "URTC_HARDWARE_ID_SLAVE": twin.HARDWARE_ID,
            "URTC_STATUS_LISTENING": twin.STATUS_LISTENING, "URTC_STATUS_ERASING": twin.STATUS_ERASING, "URTC_STATUS_RECEIVING": twin.STATUS_RECEIVING,
            "URTC_STATUS_VERIFYING": twin.STATUS_VERIFYING, "URTC_STATUS_COPYING": twin.STATUS_COPYING, "URTC_STATUS_VERIFY_OK": twin.STATUS_VERIFY_OK,
            "URTC_STATUS_VERIFY_FAIL": twin.STATUS_VERIFY_FAIL, "URTC_STATUS_ERROR": twin.STATUS_ERROR, "URTC_SLAVE_STATUS_AWAIT_CONFIRM": twin.STATUS_AWAIT_CONFIRM,
            "URTC_VERIFY_FAIL_REASON_INCOMPLETE": twin.FAIL_INCOMPLETE, "URTC_VERIFY_FAIL_REASON_CRC32": twin.FAIL_CRC32,
            "URTC_VERIFY_FAIL_REASON_HMAC": twin.FAIL_DIGEST, "URTC_VERIFY_FAIL_REASON_HARDWARE_ID": twin.FAIL_HARDWARE_ID,
            "URTC_VERIFY_FAIL_REASON_ROLLBACK": twin.FAIL_ROLLBACK, "URTC_SLAVE_VERIFY_FAIL_REASON_NOT_CONFIRMED": twin.FAIL_NOT_CONFIRMED,
        }
        for name, value in pairs.items():
            self.assertEqual(ids[name], value, name)

    def test_the_versions_the_metadata_and_the_confirmation_are_the_ones_of_the_source(self):
        common = text(BOOT / "slaveboot_common.h")
        version = tuple(int(re.search(rf"#define BOOTLOADER_VERSION_{part}\s+(\d+)", common).group(1)) for part in ("MAJOR", "MINOR", "PATCH"))
        self.assertEqual(twin.BOOTLOADER_VERSION, version)
        self.assertEqual(twin.META_RECORD_SIZE, int(re.search(r"#define META_RECORD_SIZE\s+(\d+)u", common).group(1)))
        self.assertEqual(twin.METADATA_MAGIC, int(re.search(r"#define METADATA_MAGIC_VALID\s+(0x[0-9A-Fa-f]+)UL", common).group(1), 16))
        self.assertEqual(twin.COUNTER_FLOOR_COMPILED, int(re.search(r"#define URTC_SLAVE_COUNTER_FLOOR\s+(\d+)UL", common).group(1)))
        self.assertEqual(len(twin.Meta().pack()) + 8, twin.META_RECORD_SIZE)
        confirm = text(COMMON / "urtc_slave_confirm.h")
        self.assertIn("'U', 'R', 'T', 'C', '-', 'S', 'L', 'V', '-', 'C', 'O', 'N', 'F', '-', 'V', '2'", confirm)
        self.assertEqual(int(re.search(r"URTC_SLAVE_CONFIRM_MESSAGE_SIZE\s+(\d+)u", confirm).group(1)), len(twin.confirm_message(bytes(16), bytes(32), 1, 2, 3, 4, 5)))

    def test_the_timing_and_the_buffer_are_the_ones_of_the_main_file(self):
        main = text(BOOT / "slaveboot_main.c")
        self.assertIn(f"> {twin.IDLE_ABORT_MS})", main)
        self.assertIn(f"HAL_Delay({twin.LOOP_MS})", main)
        self.assertIn(f"rx_buffer[{twin.RX_BUFFER}]", main)
        self.assertIn("hiwdg.Init.Prescaler = IWDG_PRESCALER_32", main)
        self.assertIn("hiwdg.Init.Reload = 999", main)
        self.assertEqual(twin.IWDG_MS, 32 * 1000 * 1000 // 40000)

    def test_the_properties_the_model_reproduces_are_still_in_the_source(self):
        main, protocol = text(BOOT / "slaveboot_main.c"), text(BOOT / "slaveboot_protocol.c")
        # the direction constant that describes the master writing arms the receive
        self.assertRegex(main, r"if \(TransferDirection == I2C_DIRECTION_TRANSMIT\) \{\s*//[^\n]*\n\s*HAL_I2C_Slave_Seq_Receive_IT")
        # the window: the application is entered after ListenWindowExpired says so, and not when an update has started
        self.assertIn("ListenWindowExpired(window_start, HAL_GetTick(), SLAVEBOOT_LISTEN_WINDOW_MS)", main)
        self.assertIn("if (!update_started) JumpToApplication();", main)
        self.assertRegex(text(BOOT / "slaveboot_common.h"), r"#define SLAVEBOOT_LISTEN_WINDOW_MS\s+" + str(twin.SlaveBootloader.__dataclass_fields__["listen_window_ms"].default) + "u")
        # a short write is expected to reach the receive-complete callback, which reads the count from XferCount
        self.assertIn("sizeof(rx_buffer) - hi2c->XferCount", main)
        # END and the confirmation are only queued by the callbacks; the pause before the reset is waited out by the main loop, never by a HAL_Delay
        self.assertNotIn("HAL_Delay(", protocol)
        self.assertIn("QueueEndUpdate(&rx_buffer[1])", main)
        self.assertIn("QueueConfirm(&rx_buffer[1])", main)
        self.assertIn("ServiceDeferred();", main)
        self.assertIn("RESET_PAUSE_MS 200u", protocol)
        self.assertIn("Flash_ErasePages(BACKUP_APP_ADDR, pages_needed)", protocol)
        # the ST HAL default places the tick below every other interrupt
        hal_conf = ROOT / "build" / "common" / "HAL_Include" / "stm32f3xx_hal_conf.h"
        if not hal_conf.is_file():
            self.skipTest("the ST HAL is not downloaded here (build/): the SysTick priority was not checked; everything above was")
        self.assertIn("TICK_INT_PRIORITY            ((uint32_t)(1U<<__NVIC_PRIO_BITS) - 1U)", text(hal_conf))

    def test_the_bridge_publishes_a_version_only_when_the_slave_answers_as_its_bootloader(self):
        bridge = text(ROOT / "src" / "F303-master" / "firmware_can_slavebridge.c")
        marker = int(re.search(r"#define SLAVE_BOOT_VERSION_MARKER\s+(0x[0-9A-Fa-f]+|\d+)", bridge).group(1), 0)
        answer = twin.SlaveBootloader(twin.Flash(), direction_fixed=True)
        answer.boot()
        # the model of the bootloader opens its version answer with the marker the bridge waits for
        self.assertEqual(answer.read_register(twin.REG_QUERY_VERSION, 10)[0], marker)
        # the application answers a register it does not know with its idle status (0): that is not the marker, so the bridge must refuse it
        self.assertNotEqual(marker, 0)
        self.assertRegex(bridge, r"ExpansionI2C_SlaveReadRegister\(REG_BOOT_QUERY_VERSION, version, 10\) && version\[0\] == SLAVE_BOOT_VERSION_MARKER")
        # and the source of the bootloader still builds the answer with that first byte
        self.assertIn(f"out[0] = 0x{marker:02x};", text(BOOT / "slaveboot_protocol.c"))


def sealed_slave_image(version=(0, 3, 4, 0)) -> bytes:
    """What the build leaves for the slave application after the seal step: a valid vector table, zeros up to the fixed offset, the slot, then code."""
    sys.path.insert(0, str(ROOT / "tools"))
    from image_record import image_header as ih
    raw = bytearray(twin.application_image(3000, seed=3))
    raw[0x08:0x200] = bytes(0x200 - 0x08)
    raw[ih.EMBED_OFFSET:ih.EMBED_OFFSET + 32] = ih.embedded_slot(twin.HARDWARE_ID, version)
    return ih.seal_embedded(bytes(raw), twin.HARDWARE_ID, version)


class SealedImageTests(unittest.TestCase):
    """An image the seal step made goes through the model of the slave bootloader like any other: nothing in the bootloader reads the header inside it."""

    def test_a_sealed_image_installs_through_the_confirmed_exchange_and_runs(self):
        image = sealed_slave_image()
        chip = twin.SlaveBootloader(twin.Flash(), direction_fixed=True)
        master = twin.Master(chip, image, 0, 3, 4, 1)
        self.assertEqual(master.run(), twin.STATUS_VERIFY_OK)
        chip = chip.reboot()
        self.assertEqual(twin.boot_through_window(chip), "jumped")
        meta = chip.metadata_read()
        self.assertEqual((meta.version_major, twin.minor_field_minor(meta.version_minor), twin.minor_field_patch(meta.version_minor)), (0, 3, 4))

    def test_the_header_inside_the_image_changes_nothing_in_the_digest_check(self):
        image = sealed_slave_image()
        changed = bytearray(image)
        changed[0x210] ^= 1
        chip = twin.SlaveBootloader(twin.Flash(), direction_fixed=True)
        master = twin.Master(chip, image, 0, 3, 4, 1)
        master.start()
        master.send_digest()
        master.send_counter()
        master.send_data(bytes(changed))
        master.end()
        self.assertEqual(master.status(), twin.STATUS_VERIFY_FAIL)
        self.assertIn(master.reason(), (twin.FAIL_CRC32, twin.FAIL_DIGEST))

    def test_a_sealed_image_of_the_other_board_is_refused_by_the_hardware_id(self):
        image = sealed_slave_image()
        chip = twin.SlaveBootloader(twin.Flash(), direction_fixed=True)
        master = twin.Master(chip, image, 0, 3, 4, 1, hardware_id=0x0303CC01)
        master.start()
        self.assertEqual(master.status(), twin.STATUS_VERIFY_FAIL)
        self.assertEqual(master.reason(), twin.FAIL_HARDWARE_ID)


class FlashTests(unittest.TestCase):
    def test_bits_only_go_down_until_the_page_is_erased(self):
        flash = twin.Flash()
        address = twin.BACKUP_APP_ADDR
        self.assertTrue(flash.program_halfword(address, 0x1234))
        self.assertFalse(flash.program_halfword(address, 0x1234))      # not blank any more
        self.assertEqual(flash.read(address, 2), b"\x34\x12")
        flash.erase_page(address)
        self.assertEqual(flash.read(address, 2), b"\xff\xff")

    def test_a_power_cut_tears_the_operation_it_hits(self):
        flash = twin.Flash()
        flash.cut_after = 1
        with self.assertRaises(twin.PowerCut):
            flash.program_halfword(twin.BACKUP_APP_ADDR, 0xABCD)
        self.assertEqual(flash.read(twin.BACKUP_APP_ADDR, 2), b"\xcd\xff")
        flash = twin.Flash()
        flash.data[:] = b"\x00" * len(flash.data)
        flash.cut_after = 1
        with self.assertRaises(twin.PowerCut):
            flash.erase_page(twin.BACKUP_APP_ADDR)
        self.assertEqual(flash.read(twin.BACKUP_APP_ADDR, 2), b"\xff\xff")
        self.assertEqual(flash.read(twin.BACKUP_APP_ADDR + twin.PAGE - 2, 2), b"\x00\x00")

    def test_the_version_rule_reads_an_image_without_a_patch_as_patch_zero(self):
        pack = twin.minor_field_pack
        self.assertTrue(twin.LEGACY_IS_PATCH_ZERO)
        self.assertTrue(twin.version_is_older(0, pack(4, 0), 0, pack(5, 0)))
        self.assertTrue(twin.version_is_older(0, pack(5, 0), 0, pack(5, 1)))
        # an image that names no patch is patch 0 against an installed version that has one
        self.assertTrue(twin.version_is_older(0, 5, 0, pack(5, 1)))
        self.assertFalse(twin.version_is_older(0, 5, 0, pack(5, 0)))
        self.assertFalse(twin.version_is_older(0, 5, 0, 5))
        self.assertFalse(twin.version_is_older(0, pack(5, 0), 0, 5))
        self.assertTrue(twin.version_is_older(0, pack(9, 9), 1, pack(0, 0)))

    def test_the_compatibility_mode_gives_back_the_lenient_rule(self):
        pack = twin.minor_field_pack
        self.assertFalse(twin.version_is_older(0, 5, 0, pack(5, 1), unknown_is_zero=False))
        self.assertTrue(twin.version_is_older(0, 5, 0, pack(5, 1), unknown_is_zero=True))
        self.assertTrue(twin.version_is_older(0, 4, 0, pack(5, 1), unknown_is_zero=False))


class ModelTests(unittest.TestCase):
    def test_the_scenarios_pass(self):
        problems, known = twin.run_checks()
        self.assertEqual(problems, [])
        self.assertEqual(len(known), 5)

    def test_the_address_callback_before_the_fix_made_every_register_unreachable(self):
        chip = twin.SlaveBootloader(twin.Flash(), direction_fixed=False)
        chip.boot()
        self.assertEqual(chip.master_write(bytes([twin.REG_STATUS])), 0)
        self.assertIsNone(chip.master_read(1))
        self.assertIsNone(chip.read_register(twin.REG_QUERY_VERSION, 10))

    def test_with_the_direction_fixed_every_register_answers(self):
        chip = twin.SlaveBootloader(twin.Flash(), direction_fixed=True)
        chip.boot()
        self.assertEqual(chip.read_register(twin.REG_QUERY_VERSION, 10)[0], 1)
        self.assertEqual(chip.read_register(twin.REG_QUERY_VERSION_EXT, 4)[0], twin.VERSION_EXT_MARKER)
        self.assertEqual(chip.read_register(twin.REG_CHALLENGE, 16), bytes(16))
        self.assertEqual(chip.read_register(0x55, 1), bytes([twin.STATUS_LISTENING]))
        self.assertEqual(chip.read_register(twin.REG_PROGRESS, 1), b"\xff")

    def test_a_write_longer_than_the_buffer_is_cut_to_it(self):
        chip = twin.SlaveBootloader(twin.Flash(), direction_fixed=True)
        chip.boot()
        self.assertEqual(chip.master_write(bytes(40)), twin.RX_BUFFER)

    def test_the_confirmation_binds_every_field(self):
        base = (bytes(range(16)), bytes(range(32)), twin.HARDWARE_ID, 0, 0x8104, 3000, 7)
        tag = twin.confirm_tag(*base)
        for index, changed in enumerate((bytes(16), bytes(32), 1, 1, 0x8105, 3001, 8)):
            args = list(base)
            args[index] = changed
            self.assertNotEqual(twin.confirm_tag(*args), tag, index)
        self.assertEqual(len(twin.confirm_message(*base)), 80)

    def test_a_power_cut_in_the_metadata_append_never_leaves_a_lower_floor(self):
        flash = twin.Flash()
        chip = twin.SlaveBootloader(flash, direction_fixed=True)
        chip.boot()
        twin.Master(chip, twin.application_image(3000, seed=1), counter=4).run()
        for cut in range(1, 120):
            copy = twin.Flash()
            copy.data[:] = flash.data
            copy.cut_after = cut
            victim = twin.SlaveBootloader(copy, direction_fixed=True)
            try:
                victim.metadata_write(twin.Meta(version_minor=9, size=3000, counter=9, sha256=bytes(32)))
            except twin.PowerCut:
                pass
            copy.cut_after = None
            self.assertIn(twin.SlaveBootloader(copy, direction_fixed=True).counter_floor(), (4, 9), cut)

    def test_a_chip_that_is_not_the_slave_cannot_be_updated_with_the_wrong_board_id(self):
        chip = twin.SlaveBootloader(twin.Flash(), direction_fixed=True)
        chip.boot()
        master = twin.Master(chip, twin.application_image(3000), hardware_id=twin.HARDWARE_ID ^ 0x100)
        master.start()
        self.assertEqual((master.status(), master.reason()), (twin.STATUS_VERIFY_FAIL, twin.FAIL_HARDWARE_ID))


class MainTests(unittest.TestCase):
    def test_check_prints_the_verdict_and_exits_zero(self):
        import contextlib
        import io
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(twin.main(["--check"]), 0)
        self.assertIn("SLAVE_TWIN=PASS", out.getvalue())
        self.assertEqual(sum(line.startswith("KNOWN ") for line in out.getvalue().splitlines()), 5)

    def test_the_meta_record_is_72_bytes_with_its_crc(self):
        chip = twin.SlaveBootloader(twin.Flash(), direction_fixed=True)
        chip.boot()
        chip.metadata_write(twin.Meta(size=10, counter=3))
        record = chip.flash.read(twin.METADATA_ADDR, twin.META_RECORD_SIZE)
        self.assertEqual(struct.unpack_from("<I", record, 0)[0], 1)
        self.assertEqual(struct.unpack_from("<I", record, 68)[0], zlib.crc32(record[:68]) & 0xFFFFFFFF)


if __name__ == "__main__":
    unittest.main()
