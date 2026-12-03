/*
 * Config.h
 * M5CoreVuMix - room-noise VU meter driver
 *
 * Hardware: M5Stack Core2 + M5GO Bottom2 (PDM mic) + Module Audio (ES8388)
 *
 * REQUIRED Module Audio setup:
 *   - A/B selector (S1) in position A (Core2 default): G0 = I2S_MCLK, G19 = I2S_SCLK
 *   - ES8388 ASDOUT tri-stated by firmware (register 0x0B bit 2)
 *
 * Signal sharing:
 *   G0  : PDM RX clock (2.048 MHz) and ES8388 MCLK
 *   G19 : ES8388 SCLK output -> ESP32 I2S1 BCLK input (slave)
 *   G27 : ES8388 LRCK output -> ESP32 I2S1 WS input (slave)
 *   G2  : ESP32 I2S1 DOUT -> ES8388 DAC
 *   G34 : PDM mic data -> ESP32 I2S0 PDM RX (ES8388 ASDOUT is Hi-Z)
 */

#ifndef CONFIG_H
#define CONFIG_H

#include <Arduino.h>

#define APP_FIRMWARE_NAME    "M5CoreVuMix"
#define APP_FIRMWARE_VERSION "v0.1.0"

#define SCREEN_WIDTH  320
#define SCREEN_HEIGHT 240

// --- Audio timing ---
// PDM RX runs at 32 kHz (64x oversampling, 2.048 MHz mic clock).
// The ES8388 is the I2S slave: MCLK=G0 (2.048 MHz), 256 fs -> 8 kHz DAC.
// I2S1 TX is the master; it supplies BCLK/LRCK to the codec.
#define PDM_SAMPLE_RATE      32000
#define PDM_RX_FRAMES        256
#define SAMPLE_RATE          8000.0f
#define AUDIO_DMA_BUF_LEN    64      // 8 ms at 8 kHz (matches 256 PDM frames / 4)
#define AUDIO_DMA_BUF_COUNT  8
#define AUDIO_TASK_CORE      1
#define AUDIO_ROUNDTRIP_LATENCY_MS (((float)AUDIO_DMA_BUF_LEN / SAMPLE_RATE) * 1000.0f)

// --- I2C / I2S pins (Module Audio switch A = Core2 default) ---
// G0  : PDM RX clock (2.048 MHz) AND ES8388 MCLK
// G19 : ES8388 SCLK output -> ESP32 I2S1 BCLK input (slave)
// G27 : ES8388 LRCK output -> ESP32 I2S1 WS input (slave)
// G2  : ESP32 I2S1 DOUT -> ES8388 DAC
// G34 : PDM mic data -> ESP32 I2S0 PDM RX (ES8388 ASDOUT tri-stated)
#define SYS_I2C_SDA_PIN   21
#define SYS_I2C_SCL_PIN   22
#define SYS_PDM_CLK_PIN   0
#define SYS_I2S_SCLK_PIN  19
#define SYS_I2S_LRCK_PIN  27
#define SYS_I2S_DOUT_PIN  2
#define SYS_I2S_DIN_PIN   34

// --- Mic gain (digital; the built-in PDM mic has no ES8388 PGA) ---
#define MIC_GAIN_MIN_DB     (-24.0f)
#define MIC_GAIN_MAX_DB     (60.0f)
#define MIC_GAIN_STEP_DB    (3.0f)
#define MIC_GAIN_DEFAULT_DB (30.0f)

// --- Stereo noise simulation ---
#define VU_NOISE_PRESET_COUNT 4
#define VU_NOISE_DEFAULT_PCT  20
#define VU_NOISE_K            3.0f

// --- Output ---
#define VU_VOLUME_DEFAULT 70
#define VU_VOLUME_STEP    5

// --- Scope ---
#define SCOPE_FRAMES  1024   // 42.7 ms at 24 kHz (must be a power of two)
#define SCOPE_COLUMNS 284

#define VU_DEBUG_SERIAL 1

#endif // CONFIG_H
