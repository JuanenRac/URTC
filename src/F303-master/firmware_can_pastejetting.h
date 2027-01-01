// =============================================================================
// URTC Firmware - CAN command handler: Solder Paste Jetting Valve
// (0x230/0x231, thin wrapper over the expansion slave bridge)
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#ifndef FIRMWARE_CAN_PASTEJETTING_H
#define FIRMWARE_CAN_PASTEJETTING_H

void Handle_CAN_PasteJetting(void);
void PasteValve_StopNow(void);      // tells the slave to stop its outputs, now (does nothing without an advanced expansion board)
void PasteValve_RequestStop(void);  // the same, from the next pass of the main loop
void PasteValve_Service(void);

#endif // FIRMWARE_CAN_PASTEJETTING_H
