// =============================================================================
// URTC - Boot confirmation: an application that never stays up keeps the board in the bootloader
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// A signed image can be installed whole and still not work: it hangs or faults soon after it starts, the watchdog resets the chip and the bootloader
// starts it again, for ever. With URTC_BOOT_CONFIRM_LIMIT=N (default 0: off, nothing changes) the bootloader counts its jumps to the application in a
// backup register, and the application clears the count once it has run for URTC_BOOT_CONFIRM_AFTER_MS. After N jumps in a row with no confirmation the
// bootloader does not jump again: it listens for an update. Starting an update clears the count. The old image is not brought back (there is one slot
// to run from); what this gives is a board that can be updated again over CAN. The register keeps its value across a reset and loses it with the
// power (no backup battery), so a power cycle allows N more attempts. The bootloader and the application must be built with the same two values.
// Not tried on a board.
// =============================================================================
#ifndef URTC_BOOT_CONFIRM_H
#define URTC_BOOT_CONFIRM_H

#include <stdint.h>

#ifndef URTC_BOOT_CONFIRM_LIMIT
#define URTC_BOOT_CONFIRM_LIMIT 0
#endif
#ifndef URTC_BOOT_CONFIRM_AFTER_MS
#define URTC_BOOT_CONFIRM_AFTER_MS 5000u
#endif

// The second backup register of the RTC block (the first one is URTC_BOOT_SESSION_REG): a mark in the high half, the count in the low half.
#define URTC_BOOT_CONFIRM_REG   (RTC->BKP1R)
#define URTC_BOOT_CONFIRM_MAGIC 0xB00C0000u

static inline uint32_t urtc_boot_confirm_count(uint32_t word)
{
    return ((word & 0xFFFF0000u) == URTC_BOOT_CONFIRM_MAGIC) ? (word & 0xFFFFu) : 0u;
}

// The bootloader, just before it jumps: 1 = jump (and this jump is counted), 0 = the limit is reached, stay. A limit of 0 always jumps and counts nothing.
static inline uint8_t urtc_boot_confirm_take(uint32_t limit, volatile uint32_t *reg)
{
    if (limit == 0u) return 1u;
    uint32_t count = urtc_boot_confirm_count(*reg);
    if (count >= limit) return 0u;
    *reg = URTC_BOOT_CONFIRM_MAGIC | (count + 1u);
    return 1u;
}

#endif // URTC_BOOT_CONFIRM_H
