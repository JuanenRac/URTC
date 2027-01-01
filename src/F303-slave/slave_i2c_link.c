// =============================================================================
// URTC Expansion Slave Application Firmware - I2C1 link-bus protocol
// (application mode)
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
//
// Same HAL "listen mode" pattern already verified working in this
// chip's own bootloader (slaveboot_main.c) - variable-length register
// writes handled the same way (request the buffer's own max size every
// time, compute actual bytes received from XferCount afterward), reused
// here rather than re-derived, since the earlier version of this exact
// approach already compiled, linked, and matched its own documented
// byte-counting logic. What's different here: application-mode registers
// (slave_common.h's own REG_APP_*/REG_MLX_*/REG_ADS_*/REG_PWM_*), and one
// new wrinkle the bootloader's own protocol never needed - the
// REG_MLX_RAW_CHUNK/REG_MLX_CALIBRATED_CHUNK "select chunk, then read"
// pattern needs a 1-byte payload alongside the register selector, not
// just the register number alone the way a plain read-pointer write
// works everywhere else in this protocol.
// =============================================================================
#include "stm32f3xx_hal.h"
#include "slave_common.h"
#include "slave_i2c_link.h"
#include "slave_i2c_sensors.h"
#include "slave_pwm.h"
#include "slave_write_assembler.h"

// 1 = the pieces of a register write are reassembled before they are executed, and a half-written command is dropped after a timeout (slave_write_assembler.h). 0 (default) = a write is executed as the HAL delivers it.
#ifndef URTC_SLAVE_WRITE_REASSEMBLY
#define URTC_SLAVE_WRITE_REASSEMBLY 0
#endif
#if URTC_SLAVE_WRITE_REASSEMBLY
static slave_write_asm_t write_asm;
#endif

// 1 = every write ends with a CRC-8 byte and every answer is followed by one (urtc_link_crc.h); a write whose check does not match is dropped and counted in i2c_link_crc_errors. 0 (default) = the link is what it always was. The master must be built to match, and the bootloader of the slave has no check.
#ifndef URTC_SLAVE_LINK_CRC
#define URTC_SLAVE_LINK_CRC 0
#endif
#if URTC_SLAVE_LINK_CRC
#include "urtc_link_crc.h"
#if URTC_SLAVE_WRITE_REASSEMBLY
#error "URTC_SLAVE_LINK_CRC checks a write as a whole and cannot be combined with URTC_SLAVE_WRITE_REASSEMBLY"
#endif
#define LINK_CRC_BYTES 1
#else
#define LINK_CRC_BYTES 0
#endif
volatile uint32_t i2c_link_crc_errors = 0;   // writes dropped because their check byte did not match (always 0 with URTC_SLAVE_LINK_CRC=0)

// 1 = a write by the master that stops before the receive buffer is full is executed from the end of the transaction (the HAL of this family is expected to report that
// STOP as an acknowledge failure and not to call the receive-complete callback; to be confirmed on a board). 0 (default) = only the receive-complete callback executes a write.
#ifndef URTC_SLAVE_SHORT_WRITE_DISPATCH
#define URTC_SLAVE_SHORT_WRITE_DISPATCH 0
#endif
static uint8_t rx_buffer[8 + LINK_CRC_BYTES]; // largest real write is 4 bytes (1 register + 3 payload, REG_PWM_CONFIGURE/REG_PWM_PULSE) - sized with margin; one more for the check byte
static uint8_t tx_buffer[32 + LINK_CRC_BYTES]; // largest real read is 32 bytes (REG_MLX_RAW_CHUNK/REG_MLX_CALIBRATED_CHUNK); one more for the check byte
static uint8_t pending_read_register = 0xFF;
static uint8_t pending_mlx_chunk_index = 0;
volatile uint32_t i2c_link_last_activity_tick = 0;

void I2CLink_Init(void) {
#if URTC_SLAVE_WRITE_REASSEMBLY
    swa_init(&write_asm, SWA_STALE_MS_DEFAULT);
#endif
    HAL_I2C_EnableListen_IT(&hi2c1);
}

#if URTC_SLAVE_SHORT_WRITE_DISPATCH
void HAL_I2C_SlaveRxCpltCallback(I2C_HandleTypeDef *hi2c);
static uint8_t write_armed = 0;   // a receive is running and no callback has executed it yet

// The bytes of a short write are counted from the pointer of the HAL, which it advances for every byte it stores; XferCount is not used, the error path clears it.
static void DispatchShortWrite(I2C_HandleTypeDef *hi2c) {
    if (!write_armed) return;
    write_armed = 0;
    uint32_t received = (uint32_t)(hi2c->pBuffPtr - rx_buffer);
    if (received == 0 || received >= sizeof(rx_buffer)) return;
    hi2c->XferCount = (uint16_t)(sizeof(rx_buffer) - received);
    HAL_I2C_SlaveRxCpltCallback(hi2c);
}
#endif

void HAL_I2C_AddrCallback(I2C_HandleTypeDef *hi2c, uint8_t TransferDirection, uint16_t AddrMatchCode) {
    (void)AddrMatchCode;
#if URTC_SLAVE_SHORT_WRITE_DISPATCH
    if (TransferDirection != I2C_DIRECTION_TRANSMIT) DispatchShortWrite(hi2c);   // a repeated start: the write ends here, without a STOP
#endif
    if (TransferDirection == I2C_DIRECTION_TRANSMIT) {   // the direction is the MASTER's: it transmits, so this slave receives
        HAL_I2C_Slave_Seq_Receive_IT(hi2c, rx_buffer, sizeof(rx_buffer), I2C_LAST_FRAME);
#if URTC_SLAVE_SHORT_WRITE_DISPATCH
        write_armed = 1;
#endif
    } else {
        uint8_t len = 1;
        switch (pending_read_register) {
            case REG_APP_STATUS:
                tx_buffer[0] = APP_STATUS_IDLE; // this chip has no long-running blocking operation on the application side the way STATUS_COPYING is on the bootloader side - every REG_* handler below returns well within one I2C transaction, so there's currently never a moment this would read APP_STATUS_BUSY; kept as its own register anyway for forward compatibility rather than hardcoding APP_STATUS_IDLE assumptions into callers
                len = 1;
                break;
            case REG_APP_VERSION:
                tx_buffer[0] = 0x00; // 0=application answering, mirrors the bootloader's own 1=bootloader convention on this same byte
                tx_buffer[1] = (uint8_t)(THIS_HARDWARE_ID >> 24);
                tx_buffer[2] = (uint8_t)(THIS_HARDWARE_ID >> 16);
                tx_buffer[3] = (uint8_t)(THIS_HARDWARE_ID >> 8);
                tx_buffer[4] = (uint8_t)(THIS_HARDWARE_ID);
                tx_buffer[5] = (uint8_t)(FIRMWARE_VERSION_MAJOR >> 8);
                tx_buffer[6] = (uint8_t)(FIRMWARE_VERSION_MAJOR);
                tx_buffer[7] = (uint8_t)(FIRMWARE_VERSION_MINOR >> 8);
                tx_buffer[8] = (uint8_t)(FIRMWARE_VERSION_MINOR);
                tx_buffer[9] = (uint8_t)FIRMWARE_VERSION_PATCH; // the PATCH number of this application (1..127; 0 reads as "not sent", the value the byte had while it was reserved); the master passes it on in its 0x222 companion frame
                len = 10;
                break;
            case REG_MLX_CAPTURE_STATUS:
                tx_buffer[0] = MLX_GetCaptureStatus();
                len = 1;
                break;
            case REG_MLX_RAW_CHUNK:
                MLX_GetRawChunk(pending_mlx_chunk_index, tx_buffer);
                len = 32;
                break;
            case REG_MLX_CALIBRATED_CHUNK:
                MLX_GetCalibratedChunk(pending_mlx_chunk_index, tx_buffer);
                len = 32;
                break;
            case REG_MLX_SENSOR_VARIANT:
                tx_buffer[0] = mlx_sensor_variant;
                len = 1;
                break;
            case REG_ADS_STATUS:
                tx_buffer[0] = ADS1115_Status();
                len = 1;
                break;
            case REG_ADS_READ: {
                int16_t result = ADS1115_ReadResult();
                tx_buffer[0] = (uint8_t)(((uint16_t)result) >> 8);
                tx_buffer[1] = (uint8_t)(((uint16_t)result) & 0xFF);
                len = 2;
                break;
            }
            default:
                tx_buffer[0] = APP_STATUS_IDLE;
                len = 1;
                break;
        }
#if URTC_SLAVE_LINK_CRC
        tx_buffer[len] = urtc_link_crc_answer(pending_read_register, tx_buffer, len);   // the check covers the register that was selected and the data
        len++;
#endif
        HAL_I2C_Slave_Seq_Transmit_IT(hi2c, tx_buffer, len, I2C_LAST_FRAME);
    }
}

void HAL_I2C_SlaveRxCpltCallback(I2C_HandleTypeDef *hi2c) {
#if URTC_SLAVE_SHORT_WRITE_DISPATCH
    write_armed = 0;
#endif
    uint32_t bytes_received = sizeof(rx_buffer) - hi2c->XferCount;
    if (bytes_received == 0) return;
    i2c_link_last_activity_tick = HAL_GetTick();
#if URTC_SLAVE_LINK_CRC
    {
        uint8_t body = urtc_link_crc_open(rx_buffer, (uint8_t)bytes_received);
        if (body == 0) {   // a frame with a wrong or missing check byte changes nothing, not even which register a following read returns
            i2c_link_crc_errors++;
            return;
        }
        bytes_received = body;
    }
#endif
#if URTC_SLAVE_WRITE_REASSEMBLY
    {
        const uint8_t *msg = 0;
        uint8_t msg_len = 0;
        swa_result_t result = swa_feed(&write_asm, rx_buffer, (uint8_t)bytes_received, HAL_GetTick(), &msg, &msg_len);
        if (result == SWA_DROPPED) return;
        if (result == SWA_PARTIAL) {
            if (bytes_received == 1) pending_read_register = rx_buffer[0]; // a bare register number still selects what a following read returns
            return;
        }
        for (uint8_t i = 0; i < msg_len; i++) rx_buffer[i] = msg[i];
        bytes_received = msg_len;
    }
#endif

    uint8_t reg = rx_buffer[0];

    // REG_MLX_RAW_CHUNK/REG_MLX_CALIBRATED_CHUNK are the one case in this
    // protocol where a "read setup" write carries a payload byte (the
    // chunk index) alongside the register selector, rather than being a
    // bare 1-byte register-only write the way every other read-pointer
    // selection in this protocol works - handled first and explicitly so
    // the generic 1-byte-vs-more-bytes branch below doesn't need to know
    // about this one exception.
    if (bytes_received == 2 && (reg == REG_MLX_RAW_CHUNK || reg == REG_MLX_CALIBRATED_CHUNK)) {
        pending_read_register = reg;
        pending_mlx_chunk_index = rx_buffer[1];
        return;
    }

    // REG_MLX_SENSOR_VARIANT: also a 2-byte write (register + the new
    // variant value), but a plain configuration write rather than a
    // read-pointer selection - stored directly, no capture side effect. The
    // sensor itself is initialised by the main loop (MLX_ServiceCapture):
    // at start-up the variant is always NONE, so nothing else would do it.
    if (bytes_received == 2 && reg == REG_MLX_SENSOR_VARIANT) {
        mlx_sensor_variant = rx_buffer[1];
        MLX_RequestInit();
        return;
    }

    if (bytes_received == 1) {
        pending_read_register = reg;
        if (reg == REG_MLX_TRIGGER_CAPTURE) {
            MLX_TriggerCapture();
        } else if (reg == REG_ADS_TRIGGER) {
            ADS1115_TriggerConversion();
        }
        return;
    }

    switch (reg) {
        case REG_ENTER_BOOTLOADER:
            if (bytes_received == 5 && rx_buffer[1] == 0xB0 && rx_buffer[2] == 0x07 &&
                rx_buffer[3] == 0x1D && rx_buffer[4] == 0x5A) {
                // Same shutdown-then-reset pattern as the main board's own
                // 0x7F0 handler - stop any active local PWM output before
                // resetting, since a continuous-mode pulse (duration_ms=0)
                // would otherwise keep driving its GPIO right up until the
                // reset actually takes effect.
                PWM_StopAll();
                // A plain cycle-counted busy-wait, not HAL_Delay(5) - this
                // callback runs inside the I2C1 event ISR (priority 1,0 per
                // slave_main.c), and HAL_Delay only advances by way of the
                // SysTick ISR, which HAL_Init leaves at its default lowest
                // priority and therefore can never preempt an
                // already-running I2C1 ISR to actually increment the tick.
                // HAL_Delay(5) here would never return, and the chip would
                // only recover ~0.8s later via the IWDG forcing a reset
                // instead of this intended clean one. ~320000 iterations
                // at 64MHz (see slave_main.c's own SystemClock_Config)
                // matches this project's existing settle-loop convention
                // (firmware_control_thermal.c's own ~640-iteration/10us
                // busy-wait on the main board), scaled up to ~5ms.
                for (volatile uint32_t settle = 0; settle < 320000UL; settle++);
                NVIC_SystemReset();
                // never reached
            }
            break;
        case REG_ADS_CONFIGURE:
            if (bytes_received == 3) {
                uint16_t cfg = ((uint16_t)rx_buffer[1] << 8) | rx_buffer[2];
                ADS1115_Configure(cfg);
            }
            break;
        case REG_PWM_CONFIGURE:
            if (bytes_received == 4) {
                uint8_t channel = rx_buffer[1];
                uint16_t freq = ((uint16_t)rx_buffer[2] << 8) | rx_buffer[3];
                PWM_Configure(channel, freq);
            }
            break;
        case REG_PWM_PULSE:
            if (bytes_received == 4) {
                uint8_t channel = rx_buffer[1];
                uint8_t duty = rx_buffer[2];
                uint8_t duration = rx_buffer[3];
                PWM_Pulse(channel, duty, duration);
            }
            break;
        case REG_PWM_STOP:
            if (bytes_received == 2) {
                PWM_Stop(rx_buffer[1]);
            }
            break;
        default:
            break;
    }
}

void HAL_I2C_SlaveTxCpltCallback(I2C_HandleTypeDef *hi2c) {
    (void)hi2c;
}

void HAL_I2C_ListenCpltCallback(I2C_HandleTypeDef *hi2c) {
#if URTC_SLAVE_SHORT_WRITE_DISPATCH
    DispatchShortWrite(hi2c);
#endif
    HAL_I2C_EnableListen_IT(hi2c);
}

void HAL_I2C_ErrorCallback(I2C_HandleTypeDef *hi2c) {
#if URTC_SLAVE_SHORT_WRITE_DISPATCH
    if (hi2c->ErrorCode & ~(uint32_t)HAL_I2C_ERROR_AF) write_armed = 0;   // a bus error, lost arbitration or overrun: the bytes are not trusted
#endif
    HAL_I2C_EnableListen_IT(hi2c);
}
