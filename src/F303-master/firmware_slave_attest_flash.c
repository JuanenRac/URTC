// =============================================================================
// URTC Firmware - where the master application finds the trust table and the key rotation of its own bootloader
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// The only place the application reads the flash of the bootloader: the public keys that the bootloader trusts are also the ones that vouch for the
// expansion slave's images, so there is a single table to rotate (docs/SLAVE_BOOT_CONFIRMATION.md). Kept apart from firmware_slave_attest.c so that the
// host tests, which have no flash at that address, can link the rest.
#include "firmware_slave_attest.h"
#include "urtc_flash_layout.h"

static const uint8_t *metadata_page(void *ctx, uint8_t page)
{
    (void)ctx;
    return (const uint8_t *)(uintptr_t)(page == 0u ? URTC_MASTER_METADATA_ADDR : URTC_MASTER_METADATA_B_ADDR);
}

void SlaveAttest_LoadTrustFromBootloader(void)
{
    // A table is at most 8 + 2 * 44 + 4 = 100 bytes; a closed or damaged one leaves the module with no key, and nothing is then ever confirmed.
    const UrtcMetaAbOps pages = { metadata_page, 0, 0, 0 };   // read only: nothing here erases or programs
    (void)SlaveAttest_SetKeysFromBootloader((const uint8_t *)SLAVE_ATTEST_TRUST_TABLE_ADDR, 100u, &pages);
}
