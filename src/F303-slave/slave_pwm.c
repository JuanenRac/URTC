// =============================================================================
// URTC Expansion Slave Application Firmware - Local PWM generation
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "stm32f3xx_hal.h"
#include "slave_common.h"
#include "slave_pwm.h"

// TIM1 counts at 1MHz regardless of frequency requested (PSC fixed,
// derived from SystemClock_Config's own 64MHz - see slave_main.c) - ARR
// is what actually varies per-channel to hit a given frequency. 1MHz
// resolution (1us per tick) comfortably covers every tool this firmware
// currently targets (solder paste jetting explicitly wants sub-
// millisecond precision - 1us resolution is 1000x finer than that).
#define TIM1_COUNTER_CLOCK_HZ 1000000UL

// A continuous pulse (duration 0) ends this many milliseconds after the last PWM_Pulse of its own channel: other traffic on the link does not keep it
// on. The master repeats the pulse command to hold it. 0 turns the limit off (the output then stays on while the link is alive, as before).
#ifndef URTC_SLAVE_CONTINUOUS_LIMIT_MS
#define URTC_SLAVE_CONTINUOUS_LIMIT_MS 1000u
#endif

// volatile: written from PWM_Pulse/PWM_Stop (called from the I2C1 slave RX
// interrupt via slave_i2c_link.c's own register dispatch), read/decremented
// from PWM_Tick in the main loop.
static volatile uint8_t pulse_duration_ms[PWM_CHANNEL_COUNT] = {0}; // 0 = a continuous pulse (no end of its own)
// The pulse is timed against the clock and not by counting the passes of the main loop: a pass is not always one millisecond (the capture of the thermal
// camera can hold the loop for hundreds), and a pulse counted in passes lasted that many times longer than it was asked to.
static volatile uint32_t pulse_start_tick[PWM_CHANNEL_COUNT] = {0};
// Tracks whether a channel is mid-pulse (including an indefinite
// duration_ms=0 continuous pulse, which pulse_duration_ms alone can't
// distinguish from "never started" - both read 0) - PWM_Configure uses this
// to avoid retuning the single shared ARR out from under a channel that's
// already running. Same volatile reasoning as pulse_duration_ms above.
static volatile uint8_t channel_active[PWM_CHANNEL_COUNT] = {0};
static volatile uint8_t channel_duty_percent[PWM_CHANNEL_COUNT] = {0}; // what was asked for: the compare value follows it when the period changes

// A channel whose pin carries the sensor bus in this build (PA9/PA10 with URTC_SLAVE_I2C2_PRESET=1) is not an output: it is never configured or started.
static uint8_t PWM_ChannelUsable(uint8_t channel) {
    return (uint8_t)(!(URTC_SLAVE_I2C2_PORT == GPIOA && (URTC_SLAVE_I2C2_PINS & (GPIO_PIN_8 << channel)) != 0));
}

void PWM_Init(void) {
    __HAL_RCC_TIM1_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();

    // TIM1 CH1-CH4 on PA8-PA11 (this chip's default AF6 mapping, same
    // alternate function this project already uses for TIM1 on the main
    // board's own STM32F303CC - not a coincidence, both chips are the
    // same F3 family and share this peripheral's pin mapping convention).
    GPIO_InitTypeDef GPIO_InitStruct = {0};
    for (uint8_t ch = 0; ch < PWM_CHANNEL_COUNT; ch++) {
        if (PWM_ChannelUsable(ch)) GPIO_InitStruct.Pin |= (uint16_t)(GPIO_PIN_8 << ch);
    }
    GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
    GPIO_InitStruct.Alternate = GPIO_AF6_TIM1;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

    htim1.Instance = TIM1;
    htim1.Init.Prescaler = (uint32_t)((SystemCoreClock / TIM1_COUNTER_CLOCK_HZ) - 1u);
    htim1.Init.CounterMode = TIM_COUNTERMODE_UP;
    htim1.Init.Period = 999; // placeholder 1kHz - PWM_Configure overwrites this per-channel-request before any channel actually starts
    htim1.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    htim1.Init.RepetitionCounter = 0;
    htim1.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
    HAL_TIM_PWM_Init(&htim1);

    TIM_OC_InitTypeDef sConfigOC = {0};
    sConfigOC.OCMode = TIM_OCMODE_PWM1;
    sConfigOC.Pulse = 0; // 0% duty until PWM_Pulse sets a real value
    sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
    sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
    sConfigOC.OCNPolarity = TIM_OCNPOLARITY_HIGH;
    sConfigOC.OCIdleState = TIM_OCIDLESTATE_RESET;
    sConfigOC.OCNIdleState = TIM_OCNIDLESTATE_RESET;
    HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_1);
    HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_2);
    HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_3);
    HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_4);

    // TIM1 is an advanced-control timer - its outputs stay disabled at
    // the break/dead-time-generator level until this is set, even with a
    // channel individually started, unlike this project's other, simpler
    // timers.
    __HAL_TIM_MOE_ENABLE(&htim1);
}

static uint32_t ChannelToHalChannel(uint8_t channel) {
    switch (channel) {
        case 0: return TIM_CHANNEL_1;
        case 1: return TIM_CHANNEL_2;
        case 2: return TIM_CHANNEL_3;
        default: return TIM_CHANNEL_4;
    }
}

void PWM_Configure(uint8_t channel, uint16_t frequency_hz) {
    if (channel >= PWM_CHANNEL_COUNT || frequency_hz == 0 || !PWM_ChannelUsable(channel)) return;
    // TIM1's ARR is a single register shared by all 4 output-compare
    // channels - there's no way for 2 channels to genuinely run 2
    // different frequencies at once on this hardware. Refusing to retune
    // while another channel is still mid-pulse (channel_active, including
    // an indefinite continuous pulse) avoids silently changing that
    // channel's already-running frequency out from under it - REG_ writes
    // are fire-and-forget over this link, so there's no error/nack this
    // could report back to the caller instead.
    for (uint8_t i = 0; i < PWM_CHANNEL_COUNT; i++) {
        if (i != channel && channel_active[i]) return;
    }
    uint32_t period = (TIM1_COUNTER_CLOCK_HZ / frequency_hz);
    if (period > 0) period -= 1;
    // TIM1 is a 16-bit timer on this chip - ARR bits 31:16 are reserved,
    // so a period this 1MHz-clocked calculation produces above 0xFFFF
    // (frequencies below ~16Hz) would otherwise silently truncate to its
    // low 16 bits instead of producing the requested frequency. Clamped
    // to the slowest frequency this timer can actually represent instead.
    if (period > 0xFFFF) period = 0xFFFF;
    __HAL_TIM_SET_AUTORELOAD(&htim1, period);
    // A running output keeps its duty cycle at the new period.
    if (channel_active[channel]) {
        __HAL_TIM_SET_COMPARE(&htim1, ChannelToHalChannel(channel), ((uint32_t)channel_duty_percent[channel] * (period + 1)) / 100);
    }
}

void PWM_Pulse(uint8_t channel, uint8_t duty_percent, uint8_t duration_ms) {
    if (channel >= PWM_CHANNEL_COUNT || !PWM_ChannelUsable(channel)) return;
    if (duty_percent > 100) duty_percent = 100;
    channel_duty_percent[channel] = duty_percent;
    uint32_t arr = __HAL_TIM_GET_AUTORELOAD(&htim1);
    uint32_t ccr = ((uint32_t)duty_percent * (arr + 1)) / 100;
    __HAL_TIM_SET_COMPARE(&htim1, ChannelToHalChannel(channel), ccr);
    HAL_TIM_PWM_Start(&htim1, ChannelToHalChannel(channel));
    pulse_start_tick[channel] = HAL_GetTick();
    pulse_duration_ms[channel] = duration_ms; // 0 is a continuous request: PWM_Tick never ends it
    channel_active[channel] = 1;
}

void PWM_Stop(uint8_t channel) {
    if (channel >= PWM_CHANNEL_COUNT) return;
    HAL_TIM_PWM_Stop(&htim1, ChannelToHalChannel(channel));
    pulse_duration_ms[channel] = 0;
    channel_active[channel] = 0;
}

void PWM_StopAll(void) {
    for (uint8_t ch = 0; ch < PWM_CHANNEL_COUNT; ch++) {
        PWM_Stop(ch);
    }
}

void PWM_Tick(void) {
    // Called once per main loop iteration. A timed pulse (duration_ms > 0) ends when that many milliseconds of the clock have gone by since it started,
    // however long the passes of the loop took; the comparison is on the difference so that it survives the wrap of the 32-bit counter.
    uint32_t now = HAL_GetTick();
    for (uint8_t ch = 0; ch < PWM_CHANNEL_COUNT; ch++) {
        uint32_t limit_ms = pulse_duration_ms[ch] > 0 ? pulse_duration_ms[ch] : URTC_SLAVE_CONTINUOUS_LIMIT_MS;
        if (channel_active[ch] && limit_ms > 0 && (uint32_t)(now - pulse_start_tick[ch]) >= limit_ms) {
            PWM_Stop(ch);
        }
    }
}
