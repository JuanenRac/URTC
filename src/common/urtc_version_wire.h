// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// =============================================================================
// URTC - version wire helpers shared by the main/slave bootloaders and the
// main application. Plain C99 with no STM32 HAL dependency, so
// tests/test_version_wire.c exercises exactly the code that runs on the chips.
//
// Why this exists: 0x7F9 and 0x7F4 already use all 8 bytes of a classic CAN
// frame, and 0x7F6/0x7FA are parsed by length in already-released flashers,
// so the PATCH number cannot ride in those frames without breaking them. It
// travels in three additive places instead (see docs/CANBUS.TXT, "Firmware
// PATCH number"):
//   1. A companion frame 0x7E9 sent right after 0x7F9 by the application and
//      by the bootloaders (app patch + capability flags).
//   2. The high byte of the 16-bit minor field of 0x7F4 / 0x214: it is always
//      0 in a legacy frame, so bit 7 marks "patch present" and bits 6..0
//      carry the patch.
//   3. Three extra bytes on the slave version answer (0x218).
// =============================================================================
#ifndef URTC_VERSION_WIRE_H
#define URTC_VERSION_WIRE_H

#include <stdint.h>

#include "urtc_can_ids.h" // the identifiers and constants come from the shared specification

#define URTC_CAN_ID_VERSION_PATCH URTC_CAN_ID_VERSION_PATCH_RESPONSE // companion of 0x7F9, sent by whichever side answered 0x7F8
#define URTC_SLAVE_APP_VERSION_REG 0x01u // REG_APP_VERSION of the slave application
#define URTC_SLAVE_APP_VERSION_LEN 10u // its length: byte 0 responder, 1..4 hardware id, 5..6 major, 7..8 minor, 9 patch
#define URTC_SLAVE_APP_PATCH_FRAME_DLC 3u // the master sends 3 bytes; a host that reads 2 (the first form of the frame) still gets the patch
#define URTC_SLAVE_APP_PATCH_FRAME_MIN_DLC 2u

#define URTC_MINOR_PATCH_FLAG   URTC_PATCH_FLAG // in the high byte of a minor field: a patch number follows in bits 6..0

#define URTC_PATCH_FLAG_END_UPDATE_PATCH URTC_PATCH_FLAG_ACCEPTS_IN_END_UPDATE // 0x7E9 flags bit 0: this bootloader reads the patch from the minor field of 0x7F4 / 0x214

#define URTC_VERSION_PATCH_FRAME_DLC 3u
#define URTC_SLAVE_VERSION_EXT_LEN   4u

// Packs a minor number and an optional patch into the 16-bit minor field.
// patch == URTC_PATCH_UNKNOWN (or above URTC_PATCH_MAX) yields a legacy field.
static inline uint16_t urtc_minor_field_pack(uint8_t minor, uint8_t patch)
{
    if (patch > URTC_PATCH_MAX) {
        return (uint16_t)minor;
    }
    return (uint16_t)((((uint16_t)(URTC_MINOR_PATCH_FLAG | patch)) << 8) | minor);
}

static inline uint8_t urtc_minor_field_minor(uint32_t field)
{
    return (uint8_t)(field & 0xFFu);
}

static inline uint8_t urtc_minor_field_patch(uint32_t field)
{
    uint8_t hi = (uint8_t)((field >> 8) & 0xFFu);
    return (hi & URTC_MINOR_PATCH_FLAG) ? (uint8_t)(hi & URTC_PATCH_MAX) : URTC_PATCH_UNKNOWN;
}

// Returns 1 when the incoming image is OLDER than the installed one.
// major and minor always decide. The patch decides when BOTH sides know it.
// When the installed side knows its patch and the incoming image declares none
// (the minor field of a flasher that predates the patch), `unknown_is_zero`
// chooses what that means: 0 accepts the image (the lenient rule of the shared
// conformance vectors), 1 reads it as patch 0, because the signed record of such
// an image covers patch 0 and it must not be a way to step down in patch
// without the explicit authorization of the downgrade.
static inline int urtc_version_is_older_mode(uint32_t new_major, uint32_t new_minor_field,
                                             uint32_t cur_major, uint32_t cur_minor_field,
                                             int unknown_is_zero)
{
    uint8_t new_minor = urtc_minor_field_minor(new_minor_field);
    uint8_t cur_minor = urtc_minor_field_minor(cur_minor_field);
    uint8_t new_patch = urtc_minor_field_patch(new_minor_field);
    uint8_t cur_patch = urtc_minor_field_patch(cur_minor_field);

    if (new_major != cur_major) {
        return new_major < cur_major;
    }
    if (new_minor != cur_minor) {
        return new_minor < cur_minor;
    }
    if (unknown_is_zero && new_patch == URTC_PATCH_UNKNOWN && cur_patch != URTC_PATCH_UNKNOWN) {
        new_patch = 0;
    }
    if (new_patch != URTC_PATCH_UNKNOWN && cur_patch != URTC_PATCH_UNKNOWN) {
        return new_patch < cur_patch;
    }
    return 0;
}

// The lenient rule: an image declared without a patch is never rejected
// against a same major.minor installed with a patch, and the other way round.
static inline int urtc_version_is_older(uint32_t new_major, uint32_t new_minor_field,
                                        uint32_t cur_major, uint32_t cur_minor_field)
{
    return urtc_version_is_older_mode(new_major, new_minor_field, cur_major, cur_minor_field, 0);
}

// Compatibility switch of the bootloaders. 1 (the default): an incoming image
// without a patch counts as patch 0 against an installed version that has one.
// Build with -DURTC_VERSION_LEGACY_IS_PATCH_ZERO=0 to go back to the lenient
// rule, for a fleet whose flasher still sends the minor field without a patch.
#ifndef URTC_VERSION_LEGACY_IS_PATCH_ZERO
#define URTC_VERSION_LEGACY_IS_PATCH_ZERO 1
#endif

// What the bootloaders of the main board and of the expansion board use.
static inline int urtc_version_rollback(uint32_t new_major, uint32_t new_minor_field,
                                        uint32_t cur_major, uint32_t cur_minor_field)
{
    return urtc_version_is_older_mode(new_major, new_minor_field, cur_major, cur_minor_field,
                                      URTC_VERSION_LEGACY_IS_PATCH_ZERO);
}

// 0x7E9 payload: [0] answering side (same values as 0x7F9 byte 0),
// [1] installed application patch or URTC_PATCH_UNKNOWN, [2] flags.
static inline void urtc_version_patch_frame_build(uint8_t out[URTC_VERSION_PATCH_FRAME_DLC],
                                                  uint8_t side, uint8_t app_patch, uint8_t flags)
{
    out[0] = side;
    out[1] = app_patch;
    out[2] = flags;
}

// Slave extended version register / 0x218 tail:
// [0] marker, [1] installed slave application patch or unknown,
// [2] slave bootloader minor, [3] slave bootloader patch.
static inline void urtc_slave_version_ext_build(uint8_t out[URTC_SLAVE_VERSION_EXT_LEN],
                                                uint8_t app_patch, uint8_t boot_minor, uint8_t boot_patch)
{
    out[0] = URTC_SLAVE_VERSION_EXT_MARKER;
    out[1] = app_patch;
    out[2] = boot_minor;
    out[3] = boot_patch;
}

// The patch number in the tenth byte of the slave application version answer
// (REG_APP_VERSION), or URTC_PATCH_UNKNOWN. An older slave application sends 0
// there (the byte was reserved), and 0 is read as "not sent": a patch of 0 is
// not announced, a host that does not see the companion frame treats the patch
// as unknown, exactly as before. Anything above URTC_PATCH_MAX is not a patch.
static inline uint8_t urtc_slave_app_patch_from_version(const uint8_t version[URTC_SLAVE_APP_VERSION_LEN])
{
    uint8_t patch = version[9];
    return (patch >= 1u && patch <= URTC_PATCH_MAX) ? patch : URTC_PATCH_UNKNOWN;
}

// 0x222 payload: [0] the register the patch belongs to (URTC_SLAVE_APP_VERSION_REG), [1] the patch (1..127),
// [2] the low byte of the minor number, byte 8 of the version register (the 0x221 answer holds 8 bytes and stops at
// the high byte of the minor, so this is the only place the low byte travels).
static inline void urtc_slave_app_patch_frame_build(uint8_t out[URTC_SLAVE_APP_PATCH_FRAME_DLC], uint8_t patch, uint8_t minor_low)
{
    out[0] = (uint8_t)URTC_SLAVE_APP_VERSION_REG;
    out[1] = patch;
    out[2] = minor_low;
}

// Builds the 0x218 payload on the master from the 2 legacy bytes read from the
// slave plus the optional extension. Returns the DLC: 2 without the extension
// (legacy answer, byte for byte), 5 with it.
static inline uint8_t urtc_slave_version_part2_build(uint8_t out[5], const uint8_t legacy[2],
                                                     const uint8_t *ext /* NULL or 4 bytes */)
{
    out[0] = legacy[0];
    out[1] = legacy[1];
    if (ext == 0 || ext[0] != URTC_SLAVE_VERSION_EXT_MARKER) {
        return 2u;
    }
    out[2] = ext[1];
    out[3] = ext[2];
    out[4] = ext[3];
    return 5u;
}

#endif // URTC_VERSION_WIRE_H
