// =============================================================================
// URTC Firmware - CAN command handler: Laser Engraver (0x160)
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "firmware_common.h"
#include "firmware_can_laser.h"
#include "urtc_can_ids.h"

void Handle_CAN_Laser(void) {
                if (rxHeader.StdId == URTC_CAN_ID_LASER_CMD && rxHeader.DLC >= 2 && !boot_sequence_active) {
                    laser_power_setpoint = rxData[0];
                    laser_last_kick_tick = HAL_GetTick();

                    // Duty forced to 0 unless the interlock is explicitly
                    // armed (rxData[1]==0x01) - a software floor beneath the
                    // physical interlock pin below, not a replacement for it.
                    // Without this, the PWM itself was generated purely from
                    // the power setpoint, with zero dependency on the
                    // interlock state - a host sending a nonzero power byte
                    // while leaving the interlock at 0x00 (locked) would
                    // still get real PWM out of TIM1, relying entirely on
                    // the external interlock circuit to physically cut the
                    // beam. This way, an interlock left unarmed - or a
                    // stray/malformed frame with rxData[1] anything other
                    // than exactly 0x01 - can't produce laser PWM even if
                    // that external circuit is slow, miswired, or absent.
                    uint32_t laser_duty = (rxData[1] == 0x01)
                        ? ((uint32_t)laser_power_setpoint * 3199u) / 255u // scaled for TIM1's 20kHz period
                        : 0;
                    __HAL_TIM_SET_COMPARE(&htim1, TIM_CHANNEL_1, laser_duty);
                    
                    // rxData[1] is the master's explicit interlock/safety
                    // command, independent of the power setpoint above -
                    // follows CANBUS.TXT literally: 0x01=armed=PB9 HIGH,
                    // 0x00=safe/locked=PB9 LOW.
                    // POLARITY WARNING: verify against the real interlock
                    // circuit before relying on this with the laser
                    // powered - an input that reads LOW as "enabled"
                    // could fire the laser when you expect it locked.
                    HAL_GPIO_WritePin(LASER_SAFETY_PORT, LASER_SAFETY_PIN,
                        (rxData[1] == 0x01) ? GPIO_PIN_SET : GPIO_PIN_RESET);
                }

}
