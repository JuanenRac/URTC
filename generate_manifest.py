#!/usr/bin/env python3
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# =============================================================================
# generate_manifest.py - Regenerate firmware/firmware_manifest.json
#
# PROJECT: URTC (Universal Robot Tool Controller)
# AUTHOR: JuanenRac (Electro Hobby 3D) - electrohobby3d@gmail.com
# LICENSE: GPL-3.0-or-later (same as the firmware this indexes - see LICENSE at repo root)
#
# Reads every component's own real version straight from its own source
# header (never hardcoded here) and computes a fresh CRC32 over each real
# .bin file in firmware/ - run this any time firmware/ changes and the
# manifest needs to catch up, not just after a full rebuild. Both
# build_firmware.sh and build_firmware.bat call this same script as their
# own last step, rather than each having their own separate copy of this
# logic - keeping exactly one implementation avoids the 2 build scripts
# silently drifting apart on what a "fresh" manifest actually contains.
#
# Usage: python3 generate_manifest.py [repo_root [firmware_dir]]
#   repo_root     defaults to this script's own parent directory.
#   firmware_dir  directory holding the built images and receiving the
#                 manifest and sidecars; defaults to <repo_root>/firmware.
#                 A CI run points it at build/ so tracked files stay untouched.
#
# The timestamp written into the manifest and sidecars is reproducible:
# SOURCE_DATE_EPOCH if set, else (when URTC_CI=1) the last commit date,
# else the current time.
# =============================================================================
import sys
import os
import re
import glob
import zlib
import json
import hashlib
import subprocess
from datetime import datetime, timezone

import firmware_signing


def build_timestamp(root, environ=None):
    """UTC timestamp for generated_at / build_date.

    SOURCE_DATE_EPOCH wins. In CI mode (URTC_CI=1) the last commit date
    is used so repeated runs over the same commit give identical files. A
    local build falls back to the current time.
    """
    environ = os.environ if environ is None else environ
    epoch = environ.get("SOURCE_DATE_EPOCH", "").strip()
    if not epoch and environ.get("URTC_CI") == "1":
        try:
            epoch = subprocess.run(
                ["git", "log", "-1", "--format=%ct"], cwd=root,
                capture_output=True, text=True, check=True,
            ).stdout.strip()
        except (OSError, subprocess.CalledProcessError):
            epoch = ""
    if epoch:
        try:
            moment = datetime.fromtimestamp(int(epoch), timezone.utc)
        except (ValueError, OverflowError, OSError):
            raise SystemExit(f"generate_manifest.py: invalid timestamp source {epoch!r}") from None
    else:
        moment = datetime.now(timezone.utc)
    return moment.strftime("%Y-%m-%dT%H:%M:%SZ")


def read_define(path, name):
    with open(path) as f:
        text = f.read()
    m = re.search(rf"#define\s+{name}\s+(\S+)", text)
    if not m:
        raise SystemExit(
            f"generate_manifest.py: could not find #define {name} in {path} - "
            f"manifest NOT written, check this script's own regex against that "
            f"file's real current content before trusting anything else here."
        )
    return m.group(1).rstrip("UL")


def read_hardware_id(root, path):
    """THIS_HARDWARE_ID of a component as 0x%08X. A header may give it by the name the shared specification uses (src/common/urtc_can_ids.h)."""
    value = read_define(path, "THIS_HARDWARE_ID")
    if not value[:1].isdigit():
        value = read_define(os.path.join(root, "src", "common", "urtc_can_ids.h"), value)
    try:
        number = int(value.rstrip("uUlL"), 0)
    except ValueError:
        raise SystemExit(f"generate_manifest.py: THIS_HARDWARE_ID in {path} is not a number ({value!r}) - manifest NOT written.") from None
    return f"0x{number:08X}"


def find_versioned_bin(fw_dir, prefix):
    """build_firmware.sh/.bat embed each binary's own version in its
    filename (e.g. URTC_MAIN_BOOTLOADER_v0.0.0.bin - same
    <PREFIX>_v<MAJOR>.<MINOR>.<PATCH> convention as sibling repo HYDRA-UMC's
    own build_firmware.sh) - glob for it rather than reconstructing the
    exact name here, so this script can't silently drift out of sync with
    those scripts' own naming convention."""
    matches = sorted(glob.glob(os.path.join(fw_dir, f"{prefix}_v*.bin")))
    if not matches:
        raise SystemExit(
            f"generate_manifest.py: no {prefix}_v*.bin found in {fw_dir} - "
            f"run a full build first (build_firmware.sh/.bat with no target "
            f"argument, or 'all'), manifest NOT written."
        )
    # Most-recently-built if more than one lingers (stale ones should be
    # cleaned up separately - this script indexes, it doesn't clean up).
    return max(matches, key=os.path.getmtime)


def bin_info(bin_path):
    with open(bin_path, "rb") as f:
        data = f.read()
    crc = zlib.crc32(data) & 0xFFFFFFFF
    return {
        "filename": os.path.basename(bin_path),
        "size_bytes": len(data),
        "crc32": f"0x{crc:08X}",
        # sha256 over the exact shipped bytes - what URTC-FLASHER and
        # URTC-WEB-STUDIO verify BEFORE sending a single CAN frame (the
        # bootloader's own CRC32+HMAC check is the final gate, this is the
        # early "is this the file that was published" check).
        "sha256": hashlib.sha256(data).hexdigest(),
    }


def file_info(bin_path, ext):
    path = os.path.splitext(bin_path)[0] + "." + ext
    if not os.path.exists(path):
        return None
    with open(path, "rb") as handle:
        data = handle.read()
    return {
        "filename": os.path.basename(path),
        "size_bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
    }


def component_files(fw_dir, prefix):
    """Locates PREFIX_v*.bin in firmware/ via find_versioned_bin(), then
    builds the bin/hex/elf "files" block every component entry below needs -
    one place for this so the 4 entries in main() below stay short."""
    bin_path = find_versioned_bin(fw_dir, prefix)
    return {
        "bin": bin_info(bin_path),
        "hex": file_info(bin_path, "hex"),
        "elf": file_info(bin_path, "elf"),
    }


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
    fw_dir = sys.argv[2] if len(sys.argv) > 2 else os.path.join(root, "firmware")

    mb_h = os.path.join(root, "src", "F303-master", "boot", "bootloader_common.h")
    mb_maj, mb_min, mb_pat = (
        int(read_define(mb_h, f"BOOTLOADER_VERSION_{x}")) for x in ("MAJOR", "MINOR", "PATCH")
    )
    mb_hwid = read_hardware_id(root, mb_h)

    ma_h = os.path.join(root, "src", "F303-master", "firmware_common.h")
    ma_maj, ma_min, ma_pat = (
        int(read_define(ma_h, f"FIRMWARE_VERSION_{x}")) for x in ("MAJOR", "MINOR", "PATCH")
    )
    ma_hwid = read_hardware_id(root, ma_h)

    sb_h = os.path.join(root, "src", "F303-slave", "boot", "slaveboot_common.h")
    sb_maj, sb_min, sb_pat = (
        int(read_define(sb_h, f"BOOTLOADER_VERSION_{x}")) for x in ("MAJOR", "MINOR", "PATCH")
    )
    sb_hwid = read_hardware_id(root, sb_h)

    sa_h = os.path.join(root, "src", "F303-slave", "slave_common.h")
    sa_maj, sa_min, sa_pat = (
        int(read_define(sa_h, f"FIRMWARE_VERSION_{x}")) for x in ("MAJOR", "MINOR", "PATCH")
    )
    sa_hwid = read_hardware_id(root, sa_h)

    manifest = {
        "schema_version": 1,
        "generated_at": build_timestamp(root),
        "project": {
            "name": "URTC",
            "full_name": "Universal Robot Tool Controller",
            "repository": "https://github.com/JuanenRac/URTC",
            "author": "JuanenRac (Electro Hobby 3D)",
        },
        "notes": [
            "This indexes 4 INDEPENDENT components (2 chips, each with its own "
            "bootloader and application) - version_code is only meaningful "
            "compared against an EARLIER manifest's own value for that exact "
            "same component key. Comparing version_code ACROSS different "
            "component keys means nothing.",
            "version_code = major*10000 + minor*100 + patch - bigger is newer, "
            "safe for simple numeric comparison. Don't compare version_string "
            "alphabetically.",
            "crc32 is computed over the real .bin file exactly as shipped here "
            "(standard CRC-32/ISO-HDLC), the same variant this project's own "
            "bootloader computes internally during a real update (see "
            "src/F303-master/boot/bootloader_flash.c's own CRC32_Update/"
            "CRC32_Finalize) - a mismatch against a freshly-downloaded copy "
            "means the file changed since this manifest was generated.",
            "hardware_id is what CAN 0x7F8/0x7F9 (version query) reports live "
            "from a real connected board - cross-check it against that live "
            "answer before flashing anything, not just this manifest's own "
            "filename-to-chip mapping.",
            "flash_region_max_bytes is the maximum this component could ever "
            "be, not this specific build's own actual size (see "
            "files.bin.size_bytes for that).",
            "Regenerated by generate_manifest.py, called automatically as the "
            "last step of a full build_firmware.sh/.bat run - hand-editing "
            "this file is pointless, it'll be overwritten the next time "
            "either script (or this one directly) runs.",
        ],
        "components": {
            "main_bootloader": {
                "display_name": "URTC Bootloader (main board)",
                "chip": "STM32F303CCT6",
                "hardware_id": mb_hwid,
                "version": {"major": mb_maj, "minor": mb_min, "patch": mb_pat},
                "version_string": f"{mb_maj}.{mb_min}.{mb_pat}",
                "version_code": mb_maj * 10000 + mb_min * 100 + mb_pat,
                "flash_address": "0x08000000",
                "flash_region_max_bytes": 28672,
                "files": component_files(fw_dir, "URTC_MAIN_BOOTLOADER"),
            },
            "main_application": {
                "display_name": "URTC Application Firmware (main board)",
                "chip": "STM32F303CCT6",
                "hardware_id": ma_hwid,
                "version": {"major": ma_maj, "minor": ma_min, "patch": ma_pat},
                "version_string": f"{ma_maj}.{ma_min}.{ma_pat}",
                "version_code": ma_maj * 10000 + ma_min * 100 + ma_pat,
                "flash_address": "0x08008000",
                "flash_region_max_bytes": 114688,
                "files": component_files(fw_dir, "URTC_MAIN_FIRMWARE"),
            },
            "slave_bootloader": {
                "display_name": "URTC Expansion Slave Bootloader",
                "chip": "STM32F303CBT6",
                "hardware_id": sb_hwid,
                "version": {"major": sb_maj, "minor": sb_min, "patch": sb_pat},
                "version_string": f"{sb_maj}.{sb_min}.{sb_pat}",
                "version_code": sb_maj * 10000 + sb_min * 100 + sb_pat,
                "flash_address": "0x08000000",
                "flash_region_max_bytes": 18432,
                "files": component_files(fw_dir, "URTC_SLAVE_BOOTLOADER"),
            },
            "slave_application": {
                "display_name": "URTC Expansion Slave Application",
                "chip": "STM32F303CBT6",
                "hardware_id": sa_hwid,
                "version": {"major": sa_maj, "minor": sa_min, "patch": sa_pat},
                "version_string": f"{sa_maj}.{sa_min}.{sa_pat}",
                "version_code": sa_maj * 10000 + sa_min * 100 + sa_pat,
                "flash_address": "0x08005000",
                "flash_region_max_bytes": 55296,
                "files": component_files(fw_dir, "URTC_SLAVE_FIRMWARE"),
            },
        },
    }

    # Signatures: nothing here needs a secret. The main application keeps a LEGACY HMAC for bench boards that still run an old bootloader (and a release
    # build without the private key publishes none); the expansion slave application has none at all. What authenticates an official image is the Ed25519
    # record made apart from the build (docs/SIGNATURE_SEPARATION.md in URTC-COMMON), which travels as <bin>.imgsig and not in this manifest.
    build_date = manifest["generated_at"]
    signing_info = {}
    for comp_key, board in (("main_application", "master"), ("slave_application", "slave")):
        comp = manifest["components"][comp_key]
        bin_path = os.path.join(fw_dir, comp["files"]["bin"]["filename"])
        comp["signing"] = firmware_signing.application_signing(board, bin_path)
        signing_info[comp_key] = comp["signing"]["key_kind"]
    manifest["signing_summary"] = signing_info
    if "dev" in signing_info.values():
        manifest["notes"].append(
            "key_kind \"dev\" means these images were built for the PUBLIC development trust table that also lives in this repository: they only install on "
            "a board whose bootloader was built the same way and authenticate nothing. A release (URTC_RELEASE=1) is built for the release table "
            "(keys/image_trust.json) and is signed apart from the build - see docs/FIRMWARE_SIGNING.TXT."
        )

    # Per-image sidecars next to every .bin: <bin>.sha256 (sha256sum
    # format) and <bin>.manifest.json (the format URTC-FLASHER's
    # _check_manifest and URTC-WEB-STUDIO's parseManifest already read).
    for comp_key, comp in manifest["components"].items():
        b = comp["files"]["bin"]
        bin_path = os.path.join(fw_dir, b["filename"])
        with open(bin_path + ".sha256", "w", encoding="utf-8") as f:
            f.write(f"{b['sha256']}  {b['filename']}\n")
        sidecar = {
            "component": comp_key,
            "chip": comp["chip"],
            "hardware_id": comp["hardware_id"],
            "version": comp["version_string"],
            "build_date": build_date,
            "size_bytes": b["size_bytes"],
            "crc32": b["crc32"],
            "sha256": b["sha256"],
        }
        if "signing" in comp:
            sidecar["signing_key_kind"] = comp["signing"]["key_kind"]
            if "hmac_sha256" in comp["signing"]:
                sidecar["hmac_sha256"] = comp["signing"]["hmac_sha256"]
                sidecar["signing_key_id"] = comp["signing"]["key_id"]
        with open(bin_path + ".manifest.json", "w", encoding="utf-8") as f:
            json.dump(sidecar, f, indent=2)
            f.write("\n")

    out_path = os.path.join(fw_dir, "firmware_manifest.json")
    with open(out_path, "w") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")
    print(f"firmware_manifest.json regenerated at {out_path}")
    for key, comp in manifest["components"].items():
        print(f"  {key}: v{comp['version_string']}  {comp['files']['bin']['filename']}  crc32={comp['files']['bin']['crc32']}  sha256={comp['files']['bin']['sha256'][:16]}...")


if __name__ == "__main__":
    main()
