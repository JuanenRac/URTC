#!/usr/bin/env python3
"""The boot confirmation ships switched on, in the bootloader and in the application alike."""
import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]


def read(relative):
    return (ROOT / relative).read_text(encoding="utf-8")


class BootConfirmOn(unittest.TestCase):
    def test_the_default_limit_is_three_starts(self):
        header = read("src/common/urtc_boot_confirm.h")
        self.assertEqual(re.findall(r"^#define URTC_BOOT_CONFIRM_LIMIT (\S+)", header, re.M), ["3"])

    def test_no_build_of_the_firmware_overrides_it(self):
        for name in ("build_firmware.sh", "build_firmware.bat", "tools/build_plan.json"):
            self.assertNotIn("URTC_BOOT_CONFIRM_LIMIT=0", read(name), name)

    def test_both_sides_use_the_shared_header(self):
        bootloader = read("src/F303-master/boot/bootloader_main.c")
        application = read("src/F303-master/STM32F303CC_main.c")
        self.assertIn("urtc_boot_confirm_take(URTC_BOOT_CONFIRM_LIMIT", bootloader)
        self.assertIn("HAL_GetTick() >= URTC_BOOT_CONFIRM_AFTER_MS", application)
        self.assertIn("URTC_BOOT_CONFIRM_REG = 0;", application)


if __name__ == "__main__":
    unittest.main()
