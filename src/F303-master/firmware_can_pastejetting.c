// =============================================================================
// URTC Firmware - CAN command handler: Solder Paste Jetting Valve
// (0x230/0x231, thin wrapper over the expansion slave bridge)
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
//
// doc #14 - the only one of the 13 new tools
// requiring the ADVANCED expansion board purely for its own local PWM
// (no sensor chip involved) - EXP_TMC_STEP/DIR/EN, in the sense a
// BASIC board would provide, has no PWM capability of its own; the
// slave chip's own TIM1 is what actually generates this. See
// firmware_can_slavebridge.c for the underlying I2C mechanism this
// wraps - this file only exists so a host controlling this specific
// tool doesn't need to also know the raw slave register numbers
// (REG_PWM_CONFIGURE=0x30, REG_PWM_PULSE=0x31 in slave_common.h),
// same convenience every other tool's own dedicated CAN ID already
// provides over needing to speak the underlying bus protocol directly.
// =============================================================================
#include "firmware_common.h"
#include "firmware_can_pastejetting.h"
#include "firmware_expansion_i2c.h"
#include "urtc_can_ids.h"

#define REG_APP_PWM_CONFIGURE 0x30
#define REG_APP_PWM_PULSE     0x31
#define REG_APP_PWM_STOP      0x32

// 0 (default): a pulse with no duration (an output that stays on until somebody stops it) is not relayed. 1: it is, as before.
#ifndef URTC_PASTE_ALLOW_CONTINUOUS
#define URTC_PASTE_ALLOW_CONTINUOUS 0
#endif

static volatile uint8_t paste_stop_wanted;

static uint8_t slave_has_outputs(void) {
    return (uint8_t)(expansion_board_type == 3 || expansion_board_type == 4);
}

void PasteValve_StopNow(void) {
    if (!slave_has_outputs()) return;
    for (uint8_t channel = 0; channel < 4; channel++) {
        ExpansionI2C_AppWriteRegister(REG_APP_PWM_STOP, &channel, 1);
    }
}

void PasteValve_RequestStop(void) {
    paste_stop_wanted = 1;
}

// Main loop: the outputs of the slave are told to stop after a safe stop and when a critical error latches.
void PasteValve_Service(void) {
    static uint8_t error_seen;
    uint8_t error_now = system_error_flag;
    if (error_now && !error_seen) paste_stop_wanted = 1;
    error_seen = error_now;
    if (!paste_stop_wanted) return;
    paste_stop_wanted = 0;
    PasteValve_StopNow();
}

void Handle_CAN_PasteJetting(void) {
    if (rxHeader.StdId == URTC_CAN_ID_PASTE_JETTING_CONFIG && rxHeader.DLC == 3 && !boot_sequence_active) {
        ExpansionI2C_AppWriteRegister(REG_APP_PWM_CONFIGURE, rxData, 3);
    } else if (rxHeader.StdId == URTC_CAN_ID_PASTE_JETTING_PULSE && rxHeader.DLC == 3 && !boot_sequence_active) {
        if (!URTC_PASTE_ALLOW_CONTINUOUS && rxData[1] > 0 && rxData[2] == 0) return;
        ExpansionI2C_AppWriteRegister(REG_APP_PWM_PULSE, rxData, 3);
    }
}
