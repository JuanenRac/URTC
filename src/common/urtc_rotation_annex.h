// =============================================================================
// URTC - where the master keeps the rotation of the signing key: an annex of the metadata pages A/B
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Used by a bootloader built with URTC_BL_ROTATION_COMMAND, and read (never written) by an application built with URTC_APP_VERSION_COMPAT_RELAY. Both are off by
// default. Plain C99 with no STM32 HAL dependency.
//
// The record of urtc_meta_ab.h (magic, generation, state, CRC-32) does not change. This annex sits further into the same page, at URTC_ROT_ANNEX_OFFSET, after
// the one of the version rule (urtc_vc_annex.h):
//     magic "URR1" (4) | id of the current key (8) | counter of the last command (4) | time of the host of that command (4) | CRC-32 of the 20 bytes above (4)
// The annex of a page is programmed before the magic of that page, so a page that has its magic has its annex whole: a power cut leaves the old record with the
// old rotation or the new record with the new one. A bootloader that does not know the annex drops it when it rewrites a page.
//
// What is kept is what has to survive a reset: which key is current, and the counter and time that refuse an old command sent again. The window during which the
// previous key still verifies is NOT kept: the bootloader has no clock while it is off, so after a reset only the current key verifies.
#ifndef URTC_ROTATION_ANNEX_H
#define URTC_ROTATION_ANNEX_H

#include <stdint.h>
#include <string.h>

#include "urtc_meta_ab.h"

#define URTC_ROT_ANNEX_PAYLOAD 80u            // URTC_META_STATE_BYTES: the metadata and the serial words
#define URTC_ROT_ANNEX_OFFSET  160u           // past the record and the annex of the version rule, on a half-word boundary
#define URTC_ROT_ANNEX_SIZE    24u
#define URTC_ROT_ANNEX_MAGIC   0x31525255UL   // "URR1"
#define URTC_ROT_ANNEX_KEY_ID  8u

static inline void urtc_rot_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static inline void urtc_rot_record_pack(const uint8_t key_id[URTC_ROT_ANNEX_KEY_ID], uint32_t counter, uint32_t host_time, uint8_t out[URTC_ROT_ANNEX_SIZE])
{
    urtc_rot_put32(out, URTC_ROT_ANNEX_MAGIC);
    memcpy(out + 4, key_id, URTC_ROT_ANNEX_KEY_ID);
    urtc_rot_put32(out + 12, counter);
    urtc_rot_put32(out + 16, host_time);
    urtc_rot_put32(out + 20, urtc_meta_ab_crc(out, 20u));
}

// The rotation of the newest valid record of the pages: 1 and its fields, or 0 when there is no record or no whole annex in it. Reads only.
static inline uint8_t urtc_rot_annex_load(const UrtcMetaAbOps *ops, uint8_t key_id[URTC_ROT_ANNEX_KEY_ID], uint32_t *counter, uint32_t *host_time)
{
    uint32_t generation;
    const int page = urtc_meta_ab_newest(ops, URTC_ROT_ANNEX_PAYLOAD, &generation);
    if (page < 0) return 0;
    const uint8_t *annex = ops->page_ptr(ops->ctx, (uint8_t)page) + URTC_ROT_ANNEX_OFFSET;
    if (urtc_meta_ab_load32(annex) != URTC_ROT_ANNEX_MAGIC || urtc_meta_ab_crc(annex, 20u) != urtc_meta_ab_load32(annex + 20)) return 0;
    memcpy(key_id, annex + 4, URTC_ROT_ANNEX_KEY_ID);
    *counter = urtc_meta_ab_load32(annex + 12);
    *host_time = urtc_meta_ab_load32(annex + 16);
    return 1;
}

#endif // URTC_ROTATION_ANNEX_H
