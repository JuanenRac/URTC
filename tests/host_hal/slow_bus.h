// =============================================================================
// URTC Firmware - Host tests: a CAN bus that takes time to send
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// The three mailboxes of the chip: a frame stays in one until the bus has sent it, which takes many times longer than queueing it. One frame leaves every
// bus_polls_per_frame questions about the free level; 0 means that none ever leaves (nobody on the bus acknowledges).
#ifndef URTC_TEST_SLOW_BUS_H
#define URTC_TEST_SLOW_BUS_H

#include "stm32f3xx_hal.h"

static int bus_polls_per_frame, bus_polls, bus_total_polls, bus_sent, bus_overflow;

static uint32_t bus_free_level(void)
{
    bus_total_polls++;
    if (bus_polls_per_frame > 0 && fake_tx_count > bus_sent && ++bus_polls >= bus_polls_per_frame) {
        bus_sent++;
        bus_polls = 0;
    }
    const int held = fake_tx_count - bus_sent;
    if (held > 3) bus_overflow++;
    return held >= 3 ? 0u : (uint32_t)(3 - held);
}

static void slow_bus(int polls_per_frame)
{
    bus_polls_per_frame = polls_per_frame;
    bus_polls = bus_total_polls = bus_sent = bus_overflow = 0;
    fake_tx_level_hook = bus_free_level;
}

#endif // URTC_TEST_SLOW_BUS_H
