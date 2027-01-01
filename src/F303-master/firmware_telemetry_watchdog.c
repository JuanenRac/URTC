// =============================================================================
// URTC Firmware - Per-tool telemetry (RPM) and communication watchdogs
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "firmware_common.h"
#include "firmware_telemetry_watchdog.h"
#include "fw_all_safe.h"

// The telemetry runs about every 150 ms, but the block that calls it also renders the screen and talks I2C, so the real time between two calls is longer and
// varies. Dividing by the real time since the previous call (and not by 150) keeps the figure true. A time outside 50 to 1000 ms (the first call, or a
// call after the tool was not the active one) is not a window of this measurement, so the nominal 150 ms is used.
#define RPM_WINDOW_NOMINAL_MS 150u
#define RPM_WINDOW_MIN_MS 50u
#define RPM_WINDOW_MAX_MS 1000u

static uint32_t rpm_window_ms(uint32_t *last_tick)
{
    uint32_t now = HAL_GetTick();
    uint32_t window = now - *last_tick;
    *last_tick = now;
    if (window < RPM_WINDOW_MIN_MS || window > RPM_WINDOW_MAX_MS) {
        return RPM_WINDOW_NOMINAL_MS;
    }
    return window;
}

// Revolutions per minute from the pulses counted in `window` milliseconds with `pulses_per_rev` pulses per revolution.
static uint32_t rpm_from_pulses(uint32_t pulses, uint32_t window, uint32_t pulses_per_rev)
{
    uint64_t rpm = ((uint64_t)pulses * 60000u) / ((uint64_t)window * pulses_per_rev);
    return rpm > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)rpm;
}

void Telemetry_Drill(void) {
    if(active_tool != TOOL_DRILL) return;
    // RPM conversion assumes 1 FG pulse per revolution and this function's
    // 150ms telemetry window (60000/150=400) - verify against the BL4260's
    // actual FG spec if it turns out to give more than 1 pulse/rev, same
    // as the fan assumptions.
    __disable_irq();
    uint32_t drill_pulses_captured = drill_rpm_pulses;
    drill_rpm_pulses = 0;
    __enable_irq();
    static uint32_t drill_last_tick = 0;
    drill_actual_rpm = rpm_from_pulses(drill_pulses_captured, rpm_window_ms(&drill_last_tick), 1u);
    // Sanity clamp: a single stray noise-triggered pulse count can produce a
    // physically impossible RPM figure. Beyond protecting the CAN telemetry
    // from reporting nonsense, this also keeps the 5-digit case from ever
    // reaching the OLED, where it would overflow into the tool icon's column.
    if (drill_actual_rpm > 9999) drill_actual_rpm = 9999;
}

void Telemetry_LayerFan(void) {
    if (active_tool != TOOL_3D_PRINTER) return;
    // Assumes standard 4-wire fan convention (2 FG pulses per revolution).
    // 150ms window -> RPM = pulses * (60000/150) / 2 = pulses * 200.
    // If your specific fan gives 1 pulse/revolution, change *200 to *400.
    __disable_irq();
    uint32_t layer_pulses_captured = layer_fan_rpm_pulses;
    layer_fan_rpm_pulses = 0;
    __enable_irq();
    static uint32_t layer_last_tick = 0;
    layer_fan_actual_rpm = rpm_from_pulses(layer_pulses_captured, rpm_window_ms(&layer_last_tick), 2u);
    if (layer_fan_actual_rpm > 9999) layer_fan_actual_rpm = 9999; // see drill_actual_rpm above
}

// Milliseconds since the last kick. The kicks are written by the CAN interrupt, which can run between the moment this code reads the clock and the moment it
// reads the kick: the kick is then "in the future" by a few milliseconds and the unsigned difference would be about 4 billion, so a command that had
// just arrived cut the output and latched an error. A difference that is negative as a signed number is a kick that is newer than the clock: age zero.
static inline uint32_t tick_age_ms(uint32_t now, uint32_t kick)
{
    uint32_t age = now - kick;
    return ((int32_t)age < 0) ? 0u : age;
}

void Watchdog_Safety_Laser(void) {
    if (active_tool != TOOL_LASER_ENGRAVER) return;
    
    // If power is active but the master doesn't refresh the watchdog within 250ms, full shutdown
    if (laser_power_setpoint > 0 && (tick_age_ms(HAL_GetTick(), laser_last_kick_tick) > 250)) {
        laser_power_setpoint = 0;
        __HAL_TIM_SET_COMPARE(&htim1, TIM_CHANNEL_1, 0);
        // Per CANBUS.TXT's documented polarity (PB9 LOW = safe/locked, PB9
        // HIGH = armed), a safety timeout must drive this LOW to lock the
        // interlock, not HIGH - see the POLARITY WARNING on the RX handler
        // above, which applies here too and still needs physical verification.
        HAL_GPIO_WritePin(LASER_SAFETY_PORT, LASER_SAFETY_PIN, GPIO_PIN_RESET); // Lock interlock (safe)
        RAISE_SYSTEM_ERROR(URTC_ERROR_REASON_COMMS_WATCHDOG);
    }
}

// Drill communication watchdog - the laser, layer fan, and hotend fan all
// have one, but a lost-comms drill would have
// spun at whatever speed was last commanded indefinitely). Same 250ms
// threshold and shutdown pattern as the laser above, but also actively
// brakes (PB9 LOW) rather than just cutting PWM - coasting a cutting bit
// down under its own momentum isn't good enough for a safety timeout.
void Watchdog_Safety_Drill(void) {
    if (active_tool != TOOL_DRILL) return;

    if (drill_speed > 0 && (tick_age_ms(HAL_GetTick(), drill_last_kick_tick) > 250)) {
        drill_speed = 0;
        __HAL_TIM_SET_COMPARE(&htim1, TIM_CHANNEL_1, 0);
        HAL_GPIO_WritePin(DRILL_BRAKE_PORT, DRILL_BRAKE_PIN, GPIO_PIN_RESET); // Brake (LOW, per this tool's polarity)
        RAISE_SYSTEM_ERROR(URTC_ERROR_REASON_COMMS_WATCHDOG);
    }
}

// Communication watchdog for a thermal tool - a lost umbilical while a
// heater is actively on would otherwise leave the bang-bang loop happily
// driving toward the last known target_temperature forever. Setting
// target_temperature=0 alongside system_error_flag reuses the existing,
// already-verified shutdown path each control function takes for a
// declared error, rather than duplicating pin-level logic here.
void Watchdog_Safety_SolderIron(void) {
    if (active_tool != TOOL_SOLDERING_IRON && active_tool != TOOL_HOTAIR_REWORK) return;

    if (target_temperature > 0 && (tick_age_ms(HAL_GetTick(), solder_iron_last_kick_tick) > 250)) {
        target_temperature = 0;
        RAISE_SYSTEM_ERROR(URTC_ERROR_REASON_COMMS_WATCHDOG);
    }
}

void Watchdog_Safety_HotendHeater(void) {
    if (active_tool != TOOL_3D_PRINTER) return;

    if (target_temperature > 0 && (tick_age_ms(HAL_GetTick(), hotend_heater_last_kick_tick) > 250)) {
        target_temperature = 0;
        RAISE_SYSTEM_ERROR(URTC_ERROR_REASON_COMMS_WATCHDOG);
    }
}

// Layer fan communication watchdog. Replaces the original idea
// of "emergency stop on PB6": that pin is already the extruder's TMC_ENN in this
// same tool mode, and forcing it here would have cut the driver mid-way
// through a print every time the fan dropped to 0%. This is the real,
// conflict-free emergency stop: if the master stops refreshing 0x173
// while the fan is at >0% for 1s, the PWM is shut off
// autonomously (same philosophy as the laser, just without touching PB6).
// Protocol note: as with the laser, the master must resend 0x173
// periodically even if the setpoint doesn't change, to keep this watchdog alive.
void Watchdog_Safety_LayerFan(void) {
    if (active_tool != TOOL_3D_PRINTER) return;

    if (layer_fan_duty > 0 && (tick_age_ms(HAL_GetTick(), layer_fan_last_kick_tick) > 1000)) {
        layer_fan_duty = 0;
        __HAL_TIM_SET_COMPARE(&htim1, TIM_CHANNEL_1, 0);
        RAISE_SYSTEM_ERROR(URTC_ERROR_REASON_COMMS_WATCHDOG);
    }
}

// UV Curing LED - shares TIM1_CH1 with the laser, so it gets the laser's own
// 250ms threshold rather than a fan's 1000ms: this is an optical/thermal
// hazard if left lit, not just idle airflow.
void Watchdog_Safety_UVCuring(void) {
    if (active_tool != TOOL_UV_CURING) return;

    if (uv_curing_duty > 0 && (tick_age_ms(HAL_GetTick(), uv_curing_last_kick_tick) > 250)) {
        uv_curing_duty = 0;
        __HAL_TIM_SET_COMPARE(&htim1, TIM_CHANNEL_1, 0);
        RAISE_SYSTEM_ERROR(URTC_ERROR_REASON_COMMS_WATCHDOG);
    }
}

// Hot Air Rework's own blower - the heater side of this tool already reuses
// Watchdog_Safety_SolderIron (same T12 mechanism as the soldering iron), but
// that only ever touches target_temperature, never this blower's own duty -
// same 1000ms threshold as the layer fan above, the same kind of airflow-only
// actuator sharing this project's TIM1_CH1.
void Watchdog_Safety_HotAirBlower(void) {
    if (active_tool != TOOL_HOTAIR_REWORK) return;

    if (hotair_blower_duty > 0 && (tick_age_ms(HAL_GetTick(), hotair_blower_last_kick_tick) > 1000)) {
        hotair_blower_duty = 0;
        RAISE_SYSTEM_ERROR(URTC_ERROR_REASON_COMMS_WATCHDOG);
    }
    // With no blower asked for, the output is what "off" means for this nozzle: air while it is hot, nothing once it has cooled (fw_all_safe.h).
    if (hotair_blower_duty == 0) {
        __HAL_TIM_SET_COMPARE(&htim1, TIM_CHANNEL_1, Outputs_Tim1OffCompare());
    }
}

void Telemetry_HotendFan(void) {
    if (active_tool != TOOL_3D_PRINTER) return;
    // Same 2-pulses/revolution assumption as the layer fan - adjust if this
    // fan's actual FG spec differs.
    __disable_irq();
    uint32_t hotend_pulses_captured = hotend_fan_rpm_pulses;
    hotend_fan_rpm_pulses = 0;
    __enable_irq();
    static uint32_t hotend_last_tick = 0;
    hotend_fan_actual_rpm = rpm_from_pulses(hotend_pulses_captured, rpm_window_ms(&hotend_last_tick), 2u);
    if (hotend_fan_actual_rpm > 9999) hotend_fan_actual_rpm = 9999; // see drill_actual_rpm above
}

// Deliberately NOT a comm-loss watchdog like the layer fan's. This fan cools
// the heat break/heatsink, not the printed part - if the master ever goes
// silent, leaving it RUNNING is the safer failure mode (protects against heat
// creep), not shutting it off. So instead this is a STALL detector: if duty
// is commanded >0 but the tachometer reads exactly 0 RPM 3s after starting
// (enough time to spin up), the fan has physically failed, and that's worth
// flagging regardless of what the master is doing.
void Watchdog_Safety_HotendFan(void) {
    if (active_tool != TOOL_3D_PRINTER) return;

    static uint32_t stall_start_tick = 0;

    // Minimum duty before arming: below this, many small DC fans can't
    // physically overcome static friction to start spinning at all - that's
    // not a fault, it's an intentionally very low commanded speed. Arming
    // the stall detector for any nonzero duty would false-trip on exactly
    // that case and abort an otherwise-fine print over a fan that was never
    // asked to actually turn.
    if (hotend_fan_duty > 10) {
        if (hotend_fan_actual_rpm > 0) {
            // Fan is genuinely turning - keep the stall timer reset
            stall_start_tick = HAL_GetTick();
        } else if (tick_age_ms(HAL_GetTick(), stall_start_tick) > 3000) {
            // RPM has read exactly 0 for 3 continuous seconds while duty > 0
            RAISE_SYSTEM_ERROR(URTC_ERROR_REASON_FAN_STALL);
        }
    } else {
        stall_start_tick = HAL_GetTick();
    }
}
