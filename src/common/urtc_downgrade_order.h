// =============================================================================
// URTC-COMMON - firmware_base/urtc_downgrade_order.h
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// [FIRMWARE] portable C; the twin of src/urtc_common/downgrade_order.py. The signed order that lets ONE image with an older version be installed.
//
// The order travels on 0x7FD in 11 frames of 8 bytes (the index 0..10, then 7 data bytes; 76 bytes in all and one pad byte), between the start and the end of
// the update:
//     target (4, big-endian) | key id (8) | signature (64)
// `target` is the serial the head answers with, or 0 for any board of this hardware. What the signature covers is a 64-byte message:
// "URTC-DOWNGRD-V1\0" (16) | hardware id (4) | SHA-256 of the image (32) | target (4) | key id (8). So an order names one image of one kind of board: it cannot
// be used for another image, and the bootloader computes the digest itself. It only lifts the rule of the version: the signed rollback counter still applies.
#ifndef URTC_DOWNGRADE_ORDER_H
#define URTC_DOWNGRADE_ORDER_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "urtc_ed25519.h"

#define URTC_DGO_SIZE          76u
#define URTC_DGO_CHUNKS        11u
#define URTC_DGO_CHUNK_BYTES   7u
#define URTC_DGO_ALL_CHUNKS    0x07FFu
#define URTC_DGO_KEY_ID_SIZE   8u
#define URTC_DGO_MESSAGE_SIZE  64u

// 1 when `order` allows the image with this digest on this board: the target is 0 or `serial`, the key id names one of `keys` and its signature verifies.
static inline int urtc_downgrade_order_allows(const uint8_t order[URTC_DGO_SIZE], uint32_t hardware_id, uint32_t serial, const uint8_t sha256[32],
                                              const uint8_t (*keys)[URTC_ED25519_PUBLIC_KEY_SIZE], size_t key_count)
{
    static const uint8_t domain[16] = {'U', 'R', 'T', 'C', '-', 'D', 'O', 'W', 'N', 'G', 'R', 'D', '-', 'V', '1', 0};
    const uint32_t target = ((uint32_t)order[0] << 24) | ((uint32_t)order[1] << 16) | ((uint32_t)order[2] << 8) | order[3];
    if (target != 0u && target != serial) {
        return 0;
    }
    uint8_t message[URTC_DGO_MESSAGE_SIZE];
    memcpy(message, domain, 16);
    message[16] = (uint8_t)(hardware_id >> 24);
    message[17] = (uint8_t)(hardware_id >> 16);
    message[18] = (uint8_t)(hardware_id >> 8);
    message[19] = (uint8_t)hardware_id;
    memcpy(message + 20, sha256, 32);
    memcpy(message + 52, order, 4);                          // the target
    memcpy(message + 56, order + 4, URTC_DGO_KEY_ID_SIZE);   // the key id
    for (size_t i = 0; keys != NULL && i < key_count; i++) {
        uint8_t digest[URTC_SHA512_DIGEST_SIZE];
        urtc_sha512(digest, keys[i], URTC_ED25519_PUBLIC_KEY_SIZE);
        if (memcmp(digest, order + 4, URTC_DGO_KEY_ID_SIZE) == 0) {
            return urtc_ed25519_verify(order + 12, message, sizeof message, keys[i]) == 0;
        }
    }
    return 0;
}

#endif // URTC_DOWNGRADE_ORDER_H
