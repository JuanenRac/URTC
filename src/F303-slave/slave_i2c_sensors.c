// =============================================================================
// URTC Expansion Slave Application Firmware - Local sensor bus (I2C2,
// master mode): ADS1115 and the MLX9064x family
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
//
// MLX90640 support built on Melexis's own official library
// (melexis_mlx90640/MLX90640_API.c/.h, Apache-2.0, copied unmodified into this
// project's melexis_mlx90640/ subfolder - its own copyright/license header is
// left exactly as Melexis wrote it, not replaced with this project's
// own GPL-3.0 header, since that code isn't this project's to relicense).
// MLX90641 support built the same way on melexis_mlx90641/MLX90641_API.h/.cpp
// (also Apache-2.0, also unmodified except an extern "C" linkage wrapper
// documented in that file itself) - this is a genuinely separate
// Melexis library, not a variant of the 90640's own one, hence the
// separate vendored folder and the "90641" name throughout this file's
// own second half.
//
// Both libraries expect a platform to provide the same 5-function shape
// (I2CInit/GeneralReset/Read/Write/FreqSet, per each library's own
// I2C_Driver.h), built here on this chip's existing I2C2 transport, and
// call their own public API in the sequence each one's own header
// documents: DumpEE + ExtractParameters once at init (EEPROM calibration
// constants don't change), then TriggerMeasurement + GetFrameData +
// CalculateTo per capture.
//
// Only ONE of the 3 MLX9064x family members is ever actually populated
// on a real board - mlx_sensor_variant (slave_common.h) says which.
// MLX_TriggerCapture/GetCaptureStatus/GetRawChunk/GetCalibratedChunk
// below are the single generic entry points slave_i2c_link.c's own
// register dispatch calls - they branch on that variant internally, so
// neither that dispatch code nor the main board's own CAN handlers on
// the other end of the link bus need to know or care which sensor is
// actually behind them.
// =============================================================================
#include "stm32f3xx_hal.h"
#include "slave_common.h"
#include "slave_i2c_sensors.h"
#include "slave_mlx_capture.h"

// -----------------------------------------------------------------------
// Generic I2C2 master transport
// -----------------------------------------------------------------------
#define I2C2_TIMEOUT_MS 50

#define MLX_READ_BLOCK_WORDS 32u   // 64 bytes: about 6 ms at 100 kHz, well inside the time-out of one transfer

static uint8_t I2C2_Write8(uint8_t addr, const uint8_t *data, uint16_t len) {
    return HAL_I2C_Master_Transmit(&hi2c2, addr << 1, (uint8_t*)data, len, I2C2_TIMEOUT_MS) == HAL_OK;
}

static uint8_t I2C2_Read8(uint8_t addr, uint8_t *data, uint16_t len) {
    return HAL_I2C_Master_Receive(&hi2c2, addr << 1, data, len, I2C2_TIMEOUT_MS) == HAL_OK;
}

// `words` 16-bit words from `start`, high byte first. `address_step` is how far the address of the camera moves per word (the MLX90642 counts bytes).
static uint8_t I2C2_ReadWords(uint8_t addr, uint16_t start, uint16_t words, uint16_t *data, uint16_t address_step) {
#if URTC_SLAVE_MLX_SPLIT_READ
    (void)address_step;
    uint8_t addr_buf[2] = {(uint8_t)(start >> 8), (uint8_t)(start & 0xFF)};
    if (!I2C2_Write8(addr, addr_buf, 2)) return 0;
    uint8_t raw[2];
    for (uint16_t i = 0; i < words; i++) {
        if (!I2C2_Read8(addr, raw, 2)) return 0;
        data[i] = ((uint16_t)raw[0] << 8) | raw[1];
    }
#else
    uint8_t raw[MLX_READ_BLOCK_WORDS * 2u];
    for (uint16_t done = 0; done < words; ) {
        uint16_t now = (uint16_t)(words - done);
        if (now > MLX_READ_BLOCK_WORDS) now = (uint16_t)MLX_READ_BLOCK_WORDS;
        if (HAL_I2C_Mem_Read(&hi2c2, addr << 1, (uint16_t)(start + done * address_step), I2C_MEMADD_SIZE_16BIT, raw, (uint16_t)(now * 2u), I2C2_TIMEOUT_MS) != HAL_OK) return 0;
        for (uint16_t i = 0; i < now; i++) data[done + i] = (uint16_t)(((uint16_t)raw[i * 2u] << 8) | raw[i * 2u + 1u]);
        done = (uint16_t)(done + now);
    }
#endif
    return 1;
}

// -----------------------------------------------------------------------
// ADS1115 - verified against Texas Instruments' own datasheet, no
// dependency on either MLX9064x library below. The link interrupt only notes
// what is asked for (ADS1115_Configure, ADS1115_TriggerConversion); the main
// loop (ADS1115_Service) talks to the converter and keeps the result, which
// the interrupt serves from memory.
// -----------------------------------------------------------------------
#define ADS1115_REG_CONVERSION 0x00
#define ADS1115_REG_CONFIG     0x01
#define ADS1115_OS_START_SINGLE (1 << 15)

#define ADS1115_MODE_SINGLE_SHOT (1 << 8)

static volatile uint16_t ads1115_last_config = 0x8583;
static volatile uint8_t ads_configure_wanted, ads_trigger_wanted;
static volatile uint8_t ads_status = ADS_STATUS_NONE;
static volatile int16_t ads_result;
static uint8_t ads_converting;        // main loop only
static uint32_t ads_started_tick;     // main loop only

void ADS1115_Configure(uint16_t config_reg) {
    ads1115_last_config = config_reg;
    ads_status = ADS_STATUS_PENDING;
    ads_configure_wanted = 1;
}

void ADS1115_TriggerConversion(void) {
    ads_status = ADS_STATUS_PENDING;
    ads_trigger_wanted = 1;
}

static uint8_t ADS1115_WriteConfig(uint16_t config_reg) {
    uint8_t buf[3];
    buf[0] = ADS1115_REG_CONFIG;
    buf[1] = (uint8_t)(config_reg >> 8);
    buf[2] = (uint8_t)(config_reg & 0xFF);
    return I2C2_Write8(ADS1115_I2C_ADDR, buf, 3);
}

// The longest a conversion takes at the data rate of the configuration (bits 7:5), with the 10 % tolerance of the converter.
static uint32_t ADS1115_ConversionMs(uint16_t config_reg) {
    static const uint8_t ms[8] = {140, 71, 37, 20, 11, 7, 5, 4};
    return ms[(config_reg >> 5) & 7u];
}

// The state the link reads is only taken from this pass when nothing newer was asked for meanwhile.
static void ADS1115_SetStatus(uint8_t status) {
    if (!ads_configure_wanted && !ads_trigger_wanted) ads_status = status;
}

void ADS1115_Service(void) {
    uint32_t now = HAL_GetTick();
    if (ads_configure_wanted) {
        ads_configure_wanted = 0;
        uint16_t config_reg = ads1115_last_config;
        ads_converting = 0;
        if (!ADS1115_WriteConfig(config_reg)) {
            ADS1115_SetStatus(ADS_STATUS_ERROR);
        } else if (!(config_reg & ADS1115_MODE_SINGLE_SHOT) || (config_reg & ADS1115_OS_START_SINGLE)) {
            ads_converting = 1;       // the configuration itself starts a conversion
            ads_started_tick = now;
        } else {
            ADS1115_SetStatus(ADS_STATUS_NONE);
        }
    }
    if (ads_trigger_wanted) {
        ads_trigger_wanted = 0;
        ads_converting = ADS1115_WriteConfig(ads1115_last_config | ADS1115_OS_START_SINGLE);
        ads_started_tick = now;
        ADS1115_SetStatus(ads_converting ? ADS_STATUS_PENDING : ADS_STATUS_ERROR);
    }
    if (ads_converting && (uint32_t)(now - ads_started_tick) >= ADS1115_ConversionMs(ads1115_last_config)) {
        uint8_t ptr = ADS1115_REG_CONVERSION;
        uint8_t raw[2];
        uint8_t ok = I2C2_Write8(ADS1115_I2C_ADDR, &ptr, 1) && I2C2_Read8(ADS1115_I2C_ADDR, raw, 2);
        ads_result = ok ? (int16_t)((raw[0] << 8) | raw[1]) : 0;
        ADS1115_SetStatus(ok ? ADS_STATUS_VALID : ADS_STATUS_ERROR);
        ads_converting = (uint8_t)(ok && !(ads1115_last_config & ADS1115_MODE_SINGLE_SHOT));   // continuous mode: read again after a conversion time
        ads_started_tick = now;
    }
}

int16_t ADS1115_ReadResult(void) {
    return ads_result;
}

uint8_t ADS1115_Status(void) {
    return ads_status;
}

// -----------------------------------------------------------------------
// MLX90640_I2C_Driver.h implementation - built on this file's own
// I2C2_Write8/Read8 above, 16-bit register addressing.
// -----------------------------------------------------------------------
void MLX90640_I2CInit(void) {
    // I2C2 itself is already brought up in slave_main.c
    // (MX_I2C2_Init_Master) before Sensors_Init calls this - nothing
    // sensor-specific needed here beyond that.
}

int MLX90640_I2CGeneralReset(void) {
    uint8_t reset_cmd = 0x06;
    return I2C2_Write8(0x00, &reset_cmd, 1) ? MLX90640_NO_ERROR : -MLX90640_I2C_NACK_ERROR;
}

int MLX90640_I2CRead(uint8_t slaveAddr, uint16_t startAddress, uint16_t nMemAddressRead, uint16_t *data) {
    return I2C2_ReadWords(slaveAddr, startAddress, nMemAddressRead, data, 1) ? MLX90640_NO_ERROR : -MLX90640_I2C_NACK_ERROR;
}

int MLX90640_I2CWrite(uint8_t slaveAddr, uint16_t writeAddress, uint16_t data) {
    uint8_t buf[4];
    buf[0] = (uint8_t)(writeAddress >> 8);
    buf[1] = (uint8_t)(writeAddress & 0xFF);
    buf[2] = (uint8_t)(data >> 8);
    buf[3] = (uint8_t)(data & 0xFF);
    if (!I2C2_Write8(slaveAddr, buf, 4)) return -MLX90640_I2C_WRITE_ERROR;
    return MLX90640_NO_ERROR;
}

void MLX90640_I2CFreqSet(int freq) {
    (void)freq; // no-op - see this file's own header comment
}

// -----------------------------------------------------------------------
// MLX90640 - application-level capture and chunk-serving state
// -----------------------------------------------------------------------
// volatile: written from the main loop (MLX_ServiceCapture, deferred
// there specifically so the real capture below never blocks inside an
// ISR - see MLX_TriggerCapture's own comment), read from MLX_GetCaptureStatus
// whenever the link bus (I2C1, this chip's own slave role, served entirely
// from interrupt context) is asked for it - same cross-context reasoning
// already established for i2c_link_last_activity_tick/pulse_remaining_ms
// elsewhere in this project.
static volatile uint8_t mlx90640_capture_status = MLX_CAPTURE_IDLE;
static paramsMLX90640 mlx90640_params;
static uint16_t mlx90640_frame_data[834]; // 768 pixels + 64 aux words + frameData[832]/[833] control/subpage metadata, confirmed against MLX90640_GetFrameData's own actual implementation
static float mlx90640_calibrated_frame[768];

static void MLX90640_DoInit(void) {
    static uint16_t ee_data[MLX90640_EEPROM_DUMP_NUM]; // static, not a stack local - fits this chip's 40KB RAM but not the linker script's own 1KB minimum stack reservation
    MLX90640_I2CInit();
    if (MLX90640_DumpEE(MLX90640_I2C_ADDR, ee_data) == MLX90640_NO_ERROR) {
        MLX90640_ExtractParameters(ee_data, &mlx90640_params);
    }
    // A DumpEE failure here (sensor not present/not responding) leaves
    // mlx90640_params zero-initialized - MLX_CAPTURE_ERROR is what a
    // real capture attempt reports against that state.
}

// The four joints of a capture (slave_mlx_capture.h): MLX_ServiceCapture runs them one per pass of the main loop.
static int MLX90640_CaptureTrigger(void) {
    return MLX90640_TriggerMeasurement(MLX90640_I2C_ADDR);
}

static int MLX90640_CaptureDataReady(void) {
    uint16_t status = 0;
    if (MLX90640_I2CRead(MLX90640_I2C_ADDR, MLX90640_STATUS_REG, 1, &status) != MLX90640_NO_ERROR) return -1;
    return MLX90640_GET_DATA_READY(status) ? 1 : 0;
}

#if URTC_SLAVE_MLX90640_TWO_SUBPAGES
static uint8_t mlx90640_subpages_seen;   // bit n = sub-page n has been calibrated into the image of this capture
static uint8_t mlx90640_frames_taken;

static void MLX90640_CaptureStart(void) {
    mlx90640_subpages_seen = 0;
    mlx90640_frames_taken = 0;
}

static int MLX90640_CaptureReadFrame(void) {
    int subpage = MLX90640_GetFrameData(MLX90640_I2C_ADDR, mlx90640_frame_data);   // the camera has already said the frame is ready: no waiting inside the library
    if (subpage >= 0) {
        mlx90640_subpages_seen |= (uint8_t)(1u << (subpage & 1));
        mlx90640_frames_taken++;
    }
    return subpage;
}

// After each calibration: 1 = the other sub-page is still missing, 0 = both are in the image, -1 = the camera keeps repeating the same one.
static int MLX90640_CaptureMore(void) {
    if (mlx90640_subpages_seen == 3u) return 0;
    return (mlx90640_frames_taken < MLX_CAPTURE_MAX_FRAMES) ? 1 : -1;
}
#else
static int MLX90640_CaptureReadFrame(void) {
    return MLX90640_GetFrameData(MLX90640_I2C_ADDR, mlx90640_frame_data);   // the camera has already said the frame is ready: no waiting inside the library
}
#endif

static void MLX90640_CaptureCalibrate(void) {
    float ta = MLX90640_GetTa(mlx90640_frame_data, &mlx90640_params);
    // tr defaults to ta-8 per Melexis's own reference examples,
    // emissivity 0.95 is a common non-reflective PCB/solder-mask
    // default - neither measured for this specific board, worth
    // revisiting once real hardware exists.
    float tr = ta - 8.0f;
    float emissivity = 0.95f;
    MLX90640_CalculateTo(mlx90640_frame_data, &mlx90640_params, emissivity, tr, mlx90640_calibrated_frame);
}

static void MLX90640_DoGetRawChunk(uint8_t chunk_index, uint8_t out[32]) {
    if (chunk_index >= 48) { for (int i = 0; i < 32; i++) out[i] = 0; return; }
    uint16_t base = chunk_index * 16;
    for (int i = 0; i < 16; i++) {
        out[i*2]   = (uint8_t)(mlx90640_frame_data[base+i] >> 8);
        out[i*2+1] = (uint8_t)(mlx90640_frame_data[base+i] & 0xFF);
    }
}

static void MLX90640_DoGetCalibratedChunk(uint8_t chunk_index, uint8_t out[32]) {
    if (chunk_index >= 48) { for (int i = 0; i < 32; i++) out[i] = 0; return; }
    uint16_t base = chunk_index * 16;
    for (int i = 0; i < 16; i++) {
        // Saturate rather than narrow-cast directly - a pixel above
        // ~327.67C (or below -327.68C) would otherwise silently wrap
        // instead of reporting a real, if clamped, reading - see the main
        // board's own direct driver (firmware_mlx90640_app.c) for the
        // same fix.
        float scaled = mlx90640_calibrated_frame[base+i] * MLX_TEMP_SCALE;
        int16_t v = (scaled > 32767.0f) ? 32767 : (scaled < -32768.0f) ? -32768 : (int16_t)scaled;
        out[i*2]   = (uint8_t)(((uint16_t)v) >> 8);
        out[i*2+1] = (uint8_t)(((uint16_t)v) & 0xFF);
    }
}

// -----------------------------------------------------------------------
// MLX90641_I2C_Driver.h implementation - same transport pattern as the
// MLX90640 block above, reusing this file's own I2C2_Write8/Read8.
// -----------------------------------------------------------------------
void MLX90641_I2CInit(void) {
}

int MLX90641_I2CGeneralReset(void) {
    uint8_t reset_cmd = 0x06;
    return I2C2_Write8(0x00, &reset_cmd, 1) ? 0 : -1;
}

int MLX90641_I2CRead(uint8_t slaveAddr, uint16_t startAddress, uint16_t nMemAddressRead, uint16_t *data) {
    return I2C2_ReadWords(slaveAddr, startAddress, nMemAddressRead, data, 1) ? 0 : -1;
}

int MLX90641_I2CWrite(uint8_t slaveAddr, uint16_t writeAddress, uint16_t data) {
    uint8_t buf[4];
    buf[0] = (uint8_t)(writeAddress >> 8);
    buf[1] = (uint8_t)(writeAddress & 0xFF);
    buf[2] = (uint8_t)(data >> 8);
    buf[3] = (uint8_t)(data & 0xFF);
    if (!I2C2_Write8(slaveAddr, buf, 4)) return -1;
    // Read back and verify, same as Melexis's own reference drivers -
    // matches this project's own Basic+MLX9064x direct-connection
    // transport's reasoning (firmware_mlx90641_transport.c on the main
    // board) for the same library on a different bus.
    uint16_t readback;
    if (MLX90641_I2CRead(slaveAddr, writeAddress, 1, &readback) != 0) return -1;
    if (readback != data) return -2;
    return 0;
}

void MLX90641_I2CFreqSet(int freq) {
    (void)freq;
}

// -----------------------------------------------------------------------
// MLX90641 - application-level capture and chunk-serving state
// -----------------------------------------------------------------------
#define MLX90641_I2C_ADDR 0x33
#define MLX90641_EEPROM_DUMP_NUM 832

// volatile: see mlx90640_capture_status's own comment above - same
// main-loop-writes/ISR-reads reasoning applies here.
static volatile uint8_t mlx90641_capture_status = MLX_CAPTURE_IDLE;
static paramsMLX90641 mlx90641_params;
static uint16_t mlx90641_frame_data[242]; // 192 pixels + 48 aux words + frameData[240]/[241] control/subpage metadata, confirmed against the vendored MLX90641_GetFrameData's own actual indexing
static float mlx90641_calibrated_frame[192];

static void MLX90641_DoInit(void) {
    static uint16_t ee_data[MLX90641_EEPROM_DUMP_NUM];
    MLX90641_I2CInit();
    if (MLX90641_DumpEE(MLX90641_I2C_ADDR, ee_data) == 0) {
        MLX90641_ExtractParameters(ee_data, &mlx90641_params);
    }
}

// The four joints of a capture, as for the MLX90640 above.
static int MLX90641_CaptureTrigger(void) {
    return MLX90641_TriggerMeasurement(MLX90641_I2C_ADDR);
}

static int MLX90641_CaptureDataReady(void) {
    uint16_t status = 0;
    if (MLX90641_I2CRead(MLX90641_I2C_ADDR, 0x8000, 1, &status) != 0) return -1;   // status register, bit 3 = new data (the vendored library reads it the same way)
    return (status & 0x0008) ? 1 : 0;
}

static int MLX90641_CaptureReadFrame(void) {
    return MLX90641_GetFrameData(MLX90641_I2C_ADDR, mlx90641_frame_data);
}

static void MLX90641_CaptureCalibrate(void) {
    float ta = MLX90641_GetTa(mlx90641_frame_data, &mlx90641_params);
    float tr = ta - 8.0f;
    float emissivity = 0.95f;
    MLX90641_CalculateTo(mlx90641_frame_data, &mlx90641_params, emissivity, tr, mlx90641_calibrated_frame);
}

static void MLX90641_DoGetRawChunk(uint8_t chunk_index, uint8_t out[32]) {
    if (chunk_index >= 12) { for (int i = 0; i < 32; i++) out[i] = 0; return; }
    uint16_t base = chunk_index * 16;
    for (int i = 0; i < 16; i++) {
        out[i*2]   = (uint8_t)(mlx90641_frame_data[base+i] >> 8);
        out[i*2+1] = (uint8_t)(mlx90641_frame_data[base+i] & 0xFF);
    }
}

static void MLX90641_DoGetCalibratedChunk(uint8_t chunk_index, uint8_t out[32]) {
    if (chunk_index >= 12) { for (int i = 0; i < 32; i++) out[i] = 0; return; }
    uint16_t base = chunk_index * 16;
    for (int i = 0; i < 16; i++) {
        // Saturate rather than narrow-cast directly - see
        // MLX90640_DoGetCalibratedChunk above for the full reasoning.
        float scaled = mlx90641_calibrated_frame[base+i] * MLX_TEMP_SCALE;
        int16_t v = (scaled > 32767.0f) ? 32767 : (scaled < -32768.0f) ? -32768 : (int16_t)scaled;
        out[i*2]   = (uint8_t)(((uint16_t)v) >> 8);
        out[i*2+1] = (uint8_t)(((uint16_t)v) & 0xFF);
    }
}

// -----------------------------------------------------------------------
// MLX90642_depends.h implementation - genuinely simpler transport than
// the other 2 sensors' own 5-function shape: this sensor's own Config/
// I2CCmd/WakeUp are already fully implemented inside the vendored
// MLX90642.c itself (each builds its own exact byte buffer using this
// sensor's own documented opcodes, then calls the generic I2CWrite
// below) - only 3 truly platform-specific functions needed here.
// -----------------------------------------------------------------------
int MLX90642_I2CRead(uint8_t slaveAddr, uint16_t startAddress, uint16_t nMemAddressRead, uint16_t *rData) {
    return I2C2_ReadWords(slaveAddr, startAddress, nMemAddressRead, rData, 2) ? 0 : -1;
}

int MLX90642_I2CWrite(uint8_t slaveAddr, const uint8_t *buffer, uint8_t bytesNum) {
    return I2C2_Write8(slaveAddr, buffer, bytesNum) ? 0 : -1;
}

void MLX90642_Wait_ms(uint16_t time_ms) {
    HAL_Delay(time_ms);
}

// -----------------------------------------------------------------------
// MLX90642 - application-level capture and chunk-serving state. Same
// MLX90642_GetFrameData()-based design as this project's own direct-
// connection MLX90642 driver on the main board
// (firmware_mlx90642_app.c) - see that file's own header comment for
// why GetFrameData rather than the simpler GetImage.
// -----------------------------------------------------------------------
#define MLX90642_SLAVE_I2C_ADDR SA_90642_DEFAULT

static volatile uint8_t mlx90642_capture_status = MLX_CAPTURE_IDLE;
static uint16_t mlx90642_aux[MLX90642_TOTAL_NUMBER_OF_AUX];
static uint16_t mlx90642_rawpix[MLX90642_TOTAL_NUMBER_OF_PIXELS];
static int16_t mlx90642_pixval[MLX90642_TOTAL_NUMBER_OF_PIXELS + 1];

static void MLX90642_DoInit(void) {
    // The configuration word is in the EEPROM of the sensor, which wears out: it is written only when it differs from what is wanted, not at every start.
    int mode = MLX90642_GetMeasMode(MLX90642_SLAVE_I2C_ADDR);
    if (mode < 0) {
        // Sensor not present/not responding - the capture status stays MLX_CAPTURE_IDLE; a real capture attempt against a silent bus reports
        // MLX_CAPTURE_ERROR on its own, same as the other 2 sensors' own DumpEE-failure handling.
        return;
    }
    if (mode != MLX90642_STEP_MEAS_MODE && MLX90642_SetMeasMode(MLX90642_SLAVE_I2C_ADDR, MLX90642_STEP_MEAS_MODE) < 0) {
        return;
    }
    int format = MLX90642_GetOutputFormat(MLX90642_SLAVE_I2C_ADDR);
    if (format >= 0 && format != MLX90642_TEMPERATURE_OUTPUT) {
        MLX90642_SetOutputFormat(MLX90642_SLAVE_I2C_ADDR, MLX90642_TEMPERATURE_OUTPUT);
    }
}

static void MLX90642_DoTriggerCapture(void) {
    mlx90642_capture_status = MLX_CAPTURE_BUSY;

    if (MLX90642_ClearDataReady(MLX90642_SLAVE_I2C_ADDR) < 0) {
        mlx90642_capture_status = MLX_CAPTURE_ERROR;
        return;
    }
    if (MLX90642_StartSync(MLX90642_SLAVE_I2C_ADDR) < 0) {
        mlx90642_capture_status = MLX_CAPTURE_ERROR;
        return;
    }
}

static uint8_t MLX90642_DoGetCaptureStatus(void) {
    if (mlx90642_capture_status != MLX_CAPTURE_BUSY) {
        return mlx90642_capture_status;
    }

    int ready = MLX90642_IsDataReady(MLX90642_SLAVE_I2C_ADDR);
    if (ready < 0) {
        mlx90642_capture_status = MLX_CAPTURE_ERROR;
        return mlx90642_capture_status;
    }
    if (ready != MLX90642_YES) {
        return MLX_CAPTURE_BUSY;
    }

    if (MLX90642_GetFrameData(MLX90642_SLAVE_I2C_ADDR, mlx90642_aux, mlx90642_rawpix, mlx90642_pixval) < 0) {
        mlx90642_capture_status = MLX_CAPTURE_ERROR;
        return mlx90642_capture_status;
    }

    mlx90642_capture_status = MLX_CAPTURE_READY;
    return mlx90642_capture_status;
}

static void MLX90642_DoGetRawChunk(uint8_t chunk_index, uint8_t out[32]) {
    if (chunk_index >= 48) { for (int i = 0; i < 32; i++) out[i] = 0; return; }
    uint16_t base = chunk_index * 16;
    for (int i = 0; i < 16; i++) {
        out[i*2]   = (uint8_t)(mlx90642_rawpix[base+i] >> 8);
        out[i*2+1] = (uint8_t)(mlx90642_rawpix[base+i] & 0xFF);
    }
}

static void MLX90642_DoGetCalibratedChunk(uint8_t chunk_index, uint8_t out[32]) {
    if (chunk_index >= 48) { for (int i = 0; i < 32; i++) out[i] = 0; return; }
    uint16_t base = chunk_index * 16;
    for (int i = 0; i < 16; i++) {
        // This sensor's own MLX90642_TEMPERATURE_OUTPUT is degC*50, not
        // this project's own MLX_TEMP_SCALE (degC*100) - rescaled here,
        // same as the main board's own direct driver does.
        int32_t rescaled = ((int32_t)mlx90642_pixval[base+i] * MLX_TEMP_SCALE) / 50;
        // Saturate rather than narrow-cast directly - see
        // MLX90640_DoGetCalibratedChunk above for the full reasoning.
        int16_t v = (rescaled > 32767) ? 32767 : (rescaled < -32768) ? -32768 : (int16_t)rescaled;
        out[i*2]   = (uint8_t)(((uint16_t)v) >> 8);
        out[i*2+1] = (uint8_t)(((uint16_t)v) & 0xFF);
    }
}

// -----------------------------------------------------------------------
// Generic dispatch - the only entry points slave_i2c_link.c's own
// register handling calls. Branches on mlx_sensor_variant
// (slave_common.h, MLX_VARIANT_*) so the link-bus protocol and the main
// board's own CAN handlers never need to know which sensor is actually
// behind them. MLX_VARIANT_NONE (the safe default, no sensor
// configured) is handled explicitly in every function below rather than
// falling through to MLX90640's own code path - guessing which real
// sensor might be there and reading garbage from it would be worse than
// simply reporting nothing configured.
// -----------------------------------------------------------------------
void Sensors_Init(void) {
    if (mlx_sensor_variant == MLX_VARIANT_90640) {
        MLX90640_DoInit();
    } else if (mlx_sensor_variant == MLX_VARIANT_90641) {
        MLX90641_DoInit();
    } else if (mlx_sensor_variant == MLX_VARIANT_90642) {
        MLX90642_DoInit();
    }
    // MLX_VARIANT_NONE: nothing to initialize.
}

// Set from MLX_TriggerCapture (ISR context - see its own comment) and
// consumed from MLX_ServiceCapture (main loop, slave_main.c) - a plain
// binary flag is enough here without a critical section: the only writer
// (the ISR) only ever sets it to 1, and the only reader (the main loop)
// only ever clears it right before actually starting the deferred work,
// so a request that arrives while a previous one is still being serviced
// is never lost, only picked up on the loop iteration after the current
// capture finishes.
static volatile uint8_t mlx_capture_requested = 0;
static volatile uint8_t mlx_init_requested = 0;

// The capture in flight (main loop only) and the camera it belongs to; the joints of each camera are the functions above.
static MlxCapture mlx_capture;
static uint8_t mlx_capture_variant = MLX_VARIANT_NONE;
#if URTC_SLAVE_MLX90640_TWO_SUBPAGES
static const MlxCaptureOps mlx90640_capture_ops = { MLX90640_CaptureTrigger, MLX90640_CaptureDataReady, MLX90640_CaptureReadFrame, MLX90640_CaptureCalibrate, MLX90640_CaptureStart, MLX90640_CaptureMore };
#else
static const MlxCaptureOps mlx90640_capture_ops = { MLX90640_CaptureTrigger, MLX90640_CaptureDataReady, MLX90640_CaptureReadFrame, MLX90640_CaptureCalibrate, NULL, NULL };
#endif
static const MlxCaptureOps mlx90641_capture_ops = { MLX90641_CaptureTrigger, MLX90641_CaptureDataReady, MLX90641_CaptureReadFrame, MLX90641_CaptureCalibrate, NULL, NULL };

void MLX_RequestInit(void) {
    mlx_init_requested = 1;
}

void MLX_TriggerCapture(void) {
    if (mlx_sensor_variant == MLX_VARIANT_90640 || mlx_sensor_variant == MLX_VARIANT_90641 || mlx_sensor_variant == MLX_VARIANT_90642) {
        // This runs in the I2C1 slave ISR (HAL_I2C_SlaveRxCpltCallback in
        // slave_i2c_link.c). A full capture is a sequence of blocking I2C2
        // master transactions that can take over 500 ms, which would leave
        // I2C1 deaf to the main board and starve the ~0.8 s watchdog (its
        // refresh is only reached from the main loop). So BUSY is set at once
        // and the real work is flagged for MLX_ServiceCapture, for the three
        // cameras: even the short transfers of the MLX90642 are blocking.
        if (mlx_sensor_variant == MLX_VARIANT_90640) {
            mlx90640_capture_status = MLX_CAPTURE_BUSY;
        } else if (mlx_sensor_variant == MLX_VARIANT_90641) {
            mlx90641_capture_status = MLX_CAPTURE_BUSY;
        } else {
            mlx90642_capture_status = MLX_CAPTURE_BUSY;
        }
        mlx_capture_requested = 1;
    }
    // MLX_VARIANT_NONE: no sensor configured - deliberately does
    // nothing, status stays MLX_CAPTURE_IDLE rather than silently
    // succeeding against nothing.
}

// Called once per main-loop iteration (slave_main.c) - a cheap no-op the
// overwhelming majority of the time, since a real capture is only ever
// requested when the link bus actually asks for one. Runs the same
// MLX90640_DoTriggerCapture/MLX90641_DoTriggerCapture blocking work
// MLX_TriggerCapture used to run inline, deferred here specifically to
// keep it out of I2C1's own ISR context - see MLX_TriggerCapture's own
// comment for the full reasoning.
void MLX_ServiceCapture(void) {
    if (mlx_init_requested) {
        mlx_init_requested = 0;
        if (mlx_capture_active(&mlx_capture)) {   // the capture in flight belonged to the camera that was chosen before
            mlx_capture_abort(&mlx_capture);
            mlx90640_capture_status = MLX_CAPTURE_IDLE;
            mlx90641_capture_status = MLX_CAPTURE_IDLE;
        }
        Sensors_Init();          // the sensor the master has just chosen; a capture requested meanwhile runs after it
    }
    uint32_t now = HAL_GetTick();
    if (mlx_capture_active(&mlx_capture)) {
        // One small step of the capture in flight (see slave_mlx_capture.h): the loop is back at the watchdog, the PWM tick and the failsafe after each.
        const MlxCaptureOps *ops = (mlx_capture_variant == MLX_VARIANT_90640) ? &mlx90640_capture_ops : &mlx90641_capture_ops;
        volatile uint8_t *status = (mlx_capture_variant == MLX_VARIANT_90640) ? &mlx90640_capture_status : &mlx90641_capture_status;
        int result = mlx_capture_step(&mlx_capture, ops, now);
        if (result == MLX_CAPTURE_STEP_DONE) *status = MLX_CAPTURE_READY;
        else if (result == MLX_CAPTURE_STEP_ERROR) *status = MLX_CAPTURE_ERROR;
        return;
    }
    if (!mlx_capture_requested) {
        if (mlx_sensor_variant == MLX_VARIANT_90642 && mlx90642_capture_status == MLX_CAPTURE_BUSY) MLX90642_DoGetCaptureStatus();   // one poll per pass
        return;
    }
    mlx_capture_requested = 0;
    if (mlx_sensor_variant == MLX_VARIANT_90642) {
        MLX90642_DoTriggerCapture();
        return;
    }
    if (mlx_sensor_variant != MLX_VARIANT_90640 && mlx_sensor_variant != MLX_VARIANT_90641) return;
    mlx_capture_variant = mlx_sensor_variant;
    const MlxCaptureOps *ops = (mlx_capture_variant == MLX_VARIANT_90640) ? &mlx90640_capture_ops : &mlx90641_capture_ops;
    volatile uint8_t *status = (mlx_capture_variant == MLX_VARIANT_90640) ? &mlx90640_capture_status : &mlx90641_capture_status;
    *status = MLX_CAPTURE_BUSY;
    if (mlx_capture_begin(&mlx_capture, ops, now) == MLX_CAPTURE_STEP_ERROR) *status = MLX_CAPTURE_ERROR;
}

uint8_t MLX_GetCaptureStatus(void) {
    if (mlx_sensor_variant == MLX_VARIANT_90640) return mlx90640_capture_status;
    if (mlx_sensor_variant == MLX_VARIANT_90641) return mlx90641_capture_status;
    if (mlx_sensor_variant == MLX_VARIANT_90642) return mlx90642_capture_status;   // the link interrupt reads memory only
    return MLX_CAPTURE_ERROR; // MLX_VARIANT_NONE - answered explicitly
                              // rather than silently, so a host polling
                              // this can tell "no sensor configured"
                              // apart from "chip not responding at all".
}

void MLX_GetRawChunk(uint8_t chunk_index, uint8_t out[32]) {
    if (mlx_sensor_variant == MLX_VARIANT_90640) {
        MLX90640_DoGetRawChunk(chunk_index, out);
    } else if (mlx_sensor_variant == MLX_VARIANT_90641) {
        MLX90641_DoGetRawChunk(chunk_index, out);
    } else if (mlx_sensor_variant == MLX_VARIANT_90642) {
        MLX90642_DoGetRawChunk(chunk_index, out);
    } else {
        for (int i = 0; i < 32; i++) out[i] = 0; // MLX_VARIANT_NONE
    }
}

void MLX_GetCalibratedChunk(uint8_t chunk_index, uint8_t out[32]) {
    if (mlx_sensor_variant == MLX_VARIANT_90640) {
        MLX90640_DoGetCalibratedChunk(chunk_index, out);
    } else if (mlx_sensor_variant == MLX_VARIANT_90641) {
        MLX90641_DoGetCalibratedChunk(chunk_index, out);
    } else if (mlx_sensor_variant == MLX_VARIANT_90642) {
        MLX90642_DoGetCalibratedChunk(chunk_index, out);
    } else {
        for (int i = 0; i < 32; i++) out[i] = 0; // MLX_VARIANT_NONE
    }
}

