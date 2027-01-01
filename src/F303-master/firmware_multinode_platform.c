// =============================================================================
// URTC Firmware - Several tool heads on one CAN bus, hardware-only helpers
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Kept apart from firmware_multinode.c so that file compiles on the host with
// the fake HAL; the host suite supplies recorders for these two functions.
#include "firmware_common.h"
#include "firmware_multinode.h"
#include "fw_all_safe.h"

// The real one is in firmware_can_pastejetting.c (it tells the slave of the expansion board to stop its outputs, from the main loop); a suite that does not link it keeps this empty one.
__attribute__((weak)) void PasteValve_RequestStop(void) {}

// The safe state a SAFE_STOP (or a conflict) puts the tool in: heaters off, motion
// stopped, outputs released. The same outputs the bootloader-entry command forces
// before it resets, but without the reset, and without latching system_error_flag:
// the node leaves this state through its own conditions and the normal commands.
void MultiNode_PlatformSafeState(void) {
    target_temperature = 0;
    laser_power_setpoint = 0;
    __disable_irq();
    steps_remaining = 0;
    __enable_irq();
    // The setpoints that drive the TIM1 output go to zero together with it, so the RAM does not say "on" while the PWM is off.
    drill_speed = 0;
    layer_fan_duty = 0;
    uv_curing_duty = 0;
    hotair_blower_duty = 0;
    // The pins first, then the timer, and only if this tool started it (fw_all_safe.h).
    Outputs_CutPins();
    if (htim1.Instance != NULL) {
        __HAL_TIM_SET_COMPARE(&htim1, TIM_CHANNEL_1, Outputs_Tim1OffCompare());
    }
    // TIM2 (the hotend heatsink fan) is left running on purpose, as the error path of the timer interrupt does: it keeps taking away the heat that is left.
    PasteValve_RequestStop();
}

// A 32-bit identifier from the 96-bit unique device ID, so two boards on one address can be told apart.
uint32_t MultiNode_PlatformSerial(void) {
    uint32_t w0 = HAL_GetUIDw0(), w1 = HAL_GetUIDw1(), w2 = HAL_GetUIDw2();
    return w0 ^ ((w1 << 11) | (w1 >> 21)) ^ ((w2 << 22) | (w2 >> 10));
}
