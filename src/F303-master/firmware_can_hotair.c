// =============================================================================
// URTC Firmware - CAN command handler: Hot Air Rework Nozzle (0x1E0)
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
//
// doc #10 - heating element, air turbine blower,
// thermocouple feedback for reflowing misaligned SMD parts.
//
// Heating element + thermocouple: physically the same T12 cartridge
// mechanism the soldering iron already uses (heater current and
// thermocouple signal share the same 2 conductors) - rather than
// duplicating that control loop, firmware_control_thermal.c's own
// Control_SolderingIron_PID() and firmware_telemetry_watchdog.c's own
// Watchdog_Safety_SolderIron() were both extended to also run for
// TOOL_HOTAIR_REWORK, so every safety property already verified there
// (445C ceiling, stuck-heater detection, ADC-fault handling, comms-loss
// shutdown) applies here unchanged rather than needing its own,
// separately-verified copy. This handler only sets target_temperature -
// same field, same command-byte layout the soldering iron's own 0x130
// already uses, just a different CAN ID for this tool.
//
// Blower: TIM1_CH1, same channel already shared between drill/laser/UV-
// curing/3D-printer's-own-layer-fan (only one tool is ever active at a
// time) - requires STM32F303CC_main.c's own TIM1 init condition to
// include TOOL_HOTAIR_REWORK, which it does as of this same change.
//
// No heat without air: a set-point that comes with a blower below URTC_HOTAIR_MIN_BLOWER (0 to 255, 0 turns the rule off) is not taken, and the
// refusal latches the fan error (URTC_HOTAIR_LOW_BLOWER_ERROR=0 refuses without latching it). There is no tachometer on this blower: the rule is
// about what is commanded, not about whether the turbine turns.
// =============================================================================
#include "firmware_common.h"
#include "firmware_can_hotair.h"
#include "urtc_can_ids.h"
#include "fw_all_safe.h"

#ifndef URTC_HOTAIR_MIN_BLOWER
#define URTC_HOTAIR_MIN_BLOWER 51u
#endif
#ifndef URTC_HOTAIR_LOW_BLOWER_ERROR
#define URTC_HOTAIR_LOW_BLOWER_ERROR 1
#endif

void Handle_CAN_HotAirRework(void) {
    if (rxHeader.StdId == URTC_CAN_ID_HOTAIR_CMD && rxHeader.DLC >= 3 && !boot_sequence_active) {
        target_temperature = ((uint16_t)rxData[0] << 8) | rxData[1];
        solder_iron_last_kick_tick = HAL_GetTick(); // same watchdog timer field the shared thermal loop already reads - see this file's own top note on why this tool reuses it rather than needing its own

        hotair_blower_duty = rxData[2];
        hotair_blower_last_kick_tick = HAL_GetTick();
        if (URTC_HOTAIR_MIN_BLOWER > 0u && target_temperature > 0 && hotair_blower_duty < URTC_HOTAIR_MIN_BLOWER) {
            target_temperature = 0;
            HAL_GPIO_WritePin(T12_PWM_PORT, T12_PWM_PIN, GPIO_PIN_RESET);
            if (URTC_HOTAIR_LOW_BLOWER_ERROR) RAISE_SYSTEM_ERROR(URTC_ERROR_REASON_FAN_STALL);
        }
        uint32_t blower_duty = ((uint32_t)hotair_blower_duty * 3199u) / 255u;
        if (hotair_blower_duty == 0) blower_duty = Outputs_Tim1OffCompare(); // a hot nozzle keeps its air
        __HAL_TIM_SET_COMPARE(&htim1, TIM_CHANNEL_1, blower_duty);
    }
}
