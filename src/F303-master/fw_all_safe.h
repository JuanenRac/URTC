// =============================================================================
// URTC Firmware - Cutting every output: the one list that every stop uses
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// A safe stop, an emergency stop and the entry into the bootloader cut the same outputs through this header, so a new actuator is added in one place.
// The pins come first: they need no peripheral to have been started. TIM1 and TIM2 are started only for the tools that use them, and a write through
// the handle of a timer that was never started is a fault of the processor, so the timers are only touched when their handle is set.
//
// Hot air nozzle: a hot element with no air is a hazard of its own. While the nozzle reads URTC_HOTAIR_COOL_ABOVE_C or more, "off" for TIM1 means the
// blower at URTC_HOTAIR_COOL_DUTY (0 to 255). URTC_HOTAIR_COOL_ABOVE_C=0 turns this off. Header only: every suite that links a caller has it.
// =============================================================================
#ifndef FW_ALL_SAFE_H
#define FW_ALL_SAFE_H

#include "firmware_common.h"

#ifndef URTC_HOTAIR_COOL_ABOVE_C
#define URTC_HOTAIR_COOL_ABOVE_C 100u
#endif
#ifndef URTC_HOTAIR_COOL_DUTY
#define URTC_HOTAIR_COOL_DUTY 128u
#endif

// The compare value of TIM1_CH1 for "this output is off": 0, except for a hot air nozzle that is still hot.
static inline uint32_t Outputs_Tim1OffCompare(void)
{
    if (URTC_HOTAIR_COOL_ABOVE_C > 0u && active_tool == TOOL_HOTAIR_REWORK && current_temperature >= URTC_HOTAIR_COOL_ABOVE_C) {
        return ((uint32_t)URTC_HOTAIR_COOL_DUTY * 3199u) / 255u;
    }
    return 0u;
}

// Heater, stepper driver, driver of the expansion connector and drill brake (also the lock of the laser).
static inline void Outputs_CutPins(void)
{
    HAL_GPIO_WritePin(T12_PWM_PORT, T12_PWM_PIN, GPIO_PIN_RESET);            // heater and electromagnet off
    HAL_GPIO_WritePin(TMC_ENN_PORT, TMC_ENN_PIN, GPIO_PIN_SET);              // stepper tools: HIGH disables
    HAL_GPIO_WritePin(EXP_TMC_EN_PORT, EXP_TMC_EN_PIN, GPIO_PIN_SET);        // driver of the expansion connector (crimper): HIGH disables
    HAL_GPIO_WritePin(DRILL_BRAKE_PORT, DRILL_BRAKE_PIN, GPIO_PIN_RESET);    // PB9 LOW: brakes the drill, locks the laser
}

#endif // FW_ALL_SAFE_H
