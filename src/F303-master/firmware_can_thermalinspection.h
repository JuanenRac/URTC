// =============================================================================
// URTC Firmware - CAN command handler: PCB Advanced Inspection
// (0x250-0x255, thin wrapper over the expansion slave bridge's MLX90640
// access)
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#ifndef FIRMWARE_CAN_THERMALINSPECTION_H
#define FIRMWARE_CAN_THERMALINSPECTION_H

void Handle_CAN_ThermalInspection(void);

// A chunk is four frames and the chip has three transmit mailboxes, so the last frame waits for the first to leave. This is the most times the free mailboxes are
// asked for, over the whole chunk, before the rest is given up. It is a count and not a time: the wait runs in the receive interrupt, where the tick does not
// advance. A frame takes about 0.13 ms at 1 Mbit/s (0.27 ms at 500 kbit/s); the whole count is a few milliseconds, far inside the watchdog period of 800 ms.
#ifndef URTC_THERMAL_TX_WAIT_SPINS
#define URTC_THERMAL_TX_WAIT_SPINS 4000   // the same budget as URTC_CAN_TX_WAIT_SPINS (firmware_common.h)
#endif

// The capture of a sensor wired straight to this board takes most of a second. The CAN handler (which runs in the receive interrupt) only marks it requested
// and answers BUSY to a status query; this runs it from the main loop, once per pass, after the watchdog has been refreshed.
void ThermalInspection_Service(void);

#endif // FIRMWARE_CAN_THERMALINSPECTION_H
