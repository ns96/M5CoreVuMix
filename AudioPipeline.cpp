/*
 * AudioPipeline.cpp
 *
 * Clocking architecture:
 *
 *   I2S0 PDM RX (master)  ---- G0 (2.048 MHz) ----> built-in PDM mic clock
 *                                      |
 *                                      +------------> ES8388 MCLK
 *
 *   ESP32 I2S1 TX (master)            -- G19 BCLK (512 kHz) --> ES8388 SCLK in
 *                                      -- G27 LRCK (8 kHz)   --> ES8388 LRCK in
 *                                      -- G2 DOUT -----------> ES8388 DAC
 *
 *   ES8388 ASDOUT is tri-stated (reg 0x0B bit 2), so the PDM mic owns G34.
 *
 * This keeps the mic clock and the codec clocks synchronous and avoids the
 * original ESP32 restriction that I2S MCLK can only be output on G0.
 */

#include "Config.h"
#include "AudioPipeline.h"
#include "VuMix.h"
#include <Arduino.h>
#include <M5Unified.h>
#include <Preferences.h>
#include "audio_i2c.hpp"
#include "es8388.hpp"
#include <driver/i2s_std.h>
#include <driver/i2s_pdm.h>
#include <math.h>

static AudioI2c g_AudioDevice;
static ES8388*  g_pES8388 = nullptr;

static i2s_chan_handle_t g_PdmRxHandle = nullptr;
static i2s_chan_handle_t g_TxHandle    = nullptr;

static uint8_t      g_Volume  = VU_VOLUME_DEFAULT;
static bool         g_IsMuted = false;
static TaskHandle_t g_AudioTaskHandle = nullptr;

static Preferences g_Prefs;
static bool        g_PrefsReady = false;
static bool        g_Loading    = false;

static volatile uint32_t g_PdmReads    = 0;
static volatile uint32_t g_PdmTimeouts = 0;
static volatile uint32_t g_TxWrites    = 0;
static volatile uint32_t g_TxTimeouts  = 0;

// -----------------------------------------------------------------------------
static bool ES8388_WriteReg(uint8_t reg, uint8_t data) {
    Wire1.beginTransmission(ES8388_ADDR);
    Wire1.write(reg);
    Wire1.write(data);
    return (Wire1.endTransmission() == 0);
}

// -----------------------------------------------------------------------------
// PDM RX: 32 kHz mono, PDM clock = 2.048 MHz on G0 (also ES8388 MCLK)
// -----------------------------------------------------------------------------
static bool PDM_Init(void) {
    Serial.println("[AUDIO] PDM RX: 32 kHz, clock 2.048 MHz on G0 (shared with ES8388 MCLK)");

    i2s_chan_config_t rx_chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    rx_chan.dma_desc_num  = AUDIO_DMA_BUF_COUNT;
    rx_chan.dma_frame_num = PDM_RX_FRAMES;
    rx_chan.auto_clear    = true;

    esp_err_t err = i2s_new_channel(&rx_chan, nullptr, &g_PdmRxHandle);
    if (err != ESP_OK) {
        Serial.printf("[AUDIO] PDM new_channel failed: %d\n", err);
        return false;
    }

    i2s_pdm_rx_config_t pdm_cfg = {
        .clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(PDM_SAMPLE_RATE),
        .slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .clk = (gpio_num_t)SYS_PDM_CLK_PIN,
            .din = (gpio_num_t)SYS_I2S_DIN_PIN,
            .invert_flags = {
                .clk_inv = false,
            },
        },
    };
    // 512 * 32 kHz / 8 = 2.048 MHz PDM clock (64x oversampling)
    pdm_cfg.clk_cfg.clk_src = I2S_CLK_SRC_APLL;
    pdm_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_512;

    err = i2s_channel_init_pdm_rx_mode(g_PdmRxHandle, &pdm_cfg);
    if (err != ESP_OK) {
        Serial.printf("[AUDIO] PDM init failed: %d\n", err);
        return false;
    }

    err = i2s_channel_enable(g_PdmRxHandle);
    if (err != ESP_OK) {
        Serial.printf("[AUDIO] PDM enable failed: %d\n", err);
        return false;
    }

    return true;
}

// -----------------------------------------------------------------------------
// I2S1 TX slave: the ES8388 supplies BCLK (G19) and LRCK (G27)
// -----------------------------------------------------------------------------
static bool I2S_TxInit(void) {
    Serial.println("[AUDIO] I2S1 TX: master, 8 kHz, 32-bit stereo; ES8388 is slave");

    i2s_chan_config_t tx_chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    tx_chan.dma_desc_num  = AUDIO_DMA_BUF_COUNT;
    tx_chan.dma_frame_num = AUDIO_DMA_BUF_LEN;
    tx_chan.auto_clear    = true;

    esp_err_t err = i2s_new_channel(&tx_chan, &g_TxHandle, nullptr);
    if (err != ESP_OK) {
        Serial.printf("[AUDIO] TX new_channel failed: %d\n", err);
        return false;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG((uint32_t)SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED, // ES8388 gets MCLK directly from G0
            .bclk = (gpio_num_t)SYS_I2S_SCLK_PIN,
            .ws   = (gpio_num_t)SYS_I2S_LRCK_PIN,
            .dout = (gpio_num_t)SYS_I2S_DOUT_PIN,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv   = false,
            },
        },
    };
    // Keep the PDM RX APLL untouched; BCLK/LRCK are from PLL_160M on the same crystal.
    std_cfg.clk_cfg.clk_src       = I2S_CLK_SRC_PLL_160M;
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    std_cfg.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;

    err = i2s_channel_init_std_mode(g_TxHandle, &std_cfg);
    if (err != ESP_OK) {
        Serial.printf("[AUDIO] TX init failed: %d\n", err);
        return false;
    }

    err = i2s_channel_enable(g_TxHandle);
    if (err != ESP_OK) {
        Serial.printf("[AUDIO] TX enable failed: %d\n", err);
        return false;
    }

    return true;
}

// -----------------------------------------------------------------------------
static void AudioTask(void* parameter) {
    (void)parameter;

    static int16_t pdmBuf[PDM_RX_FRAMES];
    static int32_t txBuf[AUDIO_DMA_BUF_LEN * 2];
    static float   monoBuf[AUDIO_DMA_BUF_LEN];

    size_t bytesRead = 0;
    size_t bytesWritten = 0;

    memset(txBuf, 0, sizeof(txBuf));

    for (;;) {
        esp_err_t res = i2s_channel_read(g_PdmRxHandle, pdmBuf, sizeof(pdmBuf),
                                         &bytesRead, pdMS_TO_TICKS(200));
        if (res != ESP_OK || bytesRead == 0) {
            g_PdmTimeouts = g_PdmTimeouts + 1;
            vTaskDelay(1 / portTICK_PERIOD_MS);
            continue;
        }
        g_PdmReads = g_PdmReads + 1;

        size_t pdmFrames = bytesRead / sizeof(int16_t);
        if (pdmFrames > PDM_RX_FRAMES) pdmFrames = PDM_RX_FRAMES;

        // 32 kHz -> 8 kHz, 4-tap boxcar low-pass
        size_t outFrames = pdmFrames / 4;
        if (outFrames > AUDIO_DMA_BUF_LEN) outFrames = AUDIO_DMA_BUF_LEN;

        const uint32_t t0 = ESP.getCycleCount();

        for (size_t i = 0; i < outFrames; ++i) {
            const int32_t sum = (int32_t)pdmBuf[i * 4 + 0] +
                                (int32_t)pdmBuf[i * 4 + 1] +
                                (int32_t)pdmBuf[i * 4 + 2] +
                                (int32_t)pdmBuf[i * 4 + 3];
            monoBuf[i] = (float)sum * (1.0f / (4.0f * 32768.0f));
        }

        VuMix_Process(monoBuf, txBuf, outFrames);

        const uint32_t cycles = ESP.getCycleCount() - t0;
        const float available = ((float)outFrames / SAMPLE_RATE) * 240000000.0f;
        const float cpu = (available > 0.0f) ? ((float)cycles / available) * 100.0f : 0.0f;
        VuMix_SetCpuLoad(cpu);

        if (g_IsMuted) {
            memset(txBuf, 0, outFrames * sizeof(int32_t) * 2);
        }

        esp_err_t wres = i2s_channel_write(g_TxHandle, txBuf,
                                           outFrames * sizeof(int32_t) * 2,
                                           &bytesWritten, pdMS_TO_TICKS(200));
        if (wres == ESP_OK) {
            g_TxWrites = g_TxWrites + 1;
        } else {
            g_TxTimeouts = g_TxTimeouts + 1;
        }
    }
}

// -----------------------------------------------------------------------------
bool AudioPipeline_Init(void) {
    VuMix_Init(SAMPLE_RATE);

    Serial.println("[AUDIO] Module Audio A/B switch: position A (Core2 default)");
    Serial.printf("[AUDIO] PDM clk=%d data=%d | SCLK=%d LRCK=%d DOUT=%d\n",
                  SYS_PDM_CLK_PIN, SYS_I2S_DIN_PIN,
                  SYS_I2S_SCLK_PIN, SYS_I2S_LRCK_PIN, SYS_I2S_DOUT_PIN);

    // 1. Start the PDM clock on G0 first: it is also the ES8388 MCLK.
    if (!PDM_Init()) {
        Serial.println("[AUDIO] ERROR: PDM RX init failed");
        return false;
    }

    // 2. Configure the codec. It stays an I2S slave because TRI=1 requires
    //    SCLK/LRCK to be inputs while ASDOUT is tri-stated for the PDM mic.
    g_AudioDevice.begin(&Wire1, SYS_I2C_SDA_PIN, SYS_I2C_SCL_PIN);
    delay(20);

    g_AudioDevice.setHPMode(AUDIO_HPMODE_AMERICAN);
    delay(10);
    g_AudioDevice.setFlashWriteBack();
    g_AudioDevice.setMICStatus(AUDIO_MIC_CLOSE); // module mic unused
    g_AudioDevice.setRGBBrightness(30);
    g_AudioDevice.setRGBLED(0, 0x002244);
    g_AudioDevice.setRGBLED(1, 0x000000);
    g_AudioDevice.setRGBLED(2, 0x000000);

    if (!g_pES8388) {
        g_pES8388 = new ES8388(&Wire1, SYS_I2C_SDA_PIN, SYS_I2C_SCL_PIN);
    }

    if (!g_pES8388->init()) {
        Serial.println("[AUDIO] WARNING: ES8388 init returned false");
    }

    // Hardware ALC must stay off.
    ES8388_WriteReg(ES8388_ADCCONTROL10, 0x00);
    ES8388_WriteReg(ES8388_ADCCONTROL11, 0x00);
    ES8388_WriteReg(ES8388_ADCCONTROL12, 0x00);
    ES8388_WriteReg(ES8388_ADCCONTROL13, 0x00);
    ES8388_WriteReg(ES8388_ADCCONTROL14, 0x00);

    g_pES8388->setDACOutput(DAC_OUTPUT_OUT1);
    g_pES8388->setBitsSample(ES_MODULE_DAC, BIT_LENGTH_32BITS);

    // Library defaults assume 12.288 MHz MCLK. Override for 2.048 MHz:
    //   ES8388 stays in slave mode (TRI requires SCLK/LRCK to be inputs);
    //   DAC Fs = MCLK/256 (8 kHz).
    g_pES8388->setSampleRate(SAMPLE_RATE_8K);
    ES8388_WriteReg(ES8388_MASTERMODE, 0x00);   // slave serial port
    ES8388_WriteReg(ES8388_ADCCONTROL5, 0x02);  // ADC FsRatio=256 (ADC off)
    ES8388_WriteReg(ES8388_DACCONTROL2, 0x02);  // DAC FsRatio=256 -> 8 kHz

    g_pES8388->setMixSourceSelect(MIXADC, MIXADC);

    ES8388_WriteReg(ES8388_DACCONTROL17, 0x88);
    ES8388_WriteReg(ES8388_DACCONTROL18, 0x38);
    ES8388_WriteReg(ES8388_DACCONTROL19, 0x38);
    ES8388_WriteReg(ES8388_DACCONTROL20, 0x88);
    ES8388_WriteReg(ES8388_DACCONTROL21, 0x80);

    // Share G34 with the PDM mic.
    ES8388_WriteReg(ES8388_ADCCONTROL3, 0x04); // TRI=1: ASDOUT tri-stated
    ES8388_WriteReg(ES8388_ADCPOWER, 0xFF);    // ADC/analog inputs off

    // 3. Start the I2S1 master transmitter; the codec consumes BCLK/LRCK.
    if (!I2S_TxInit()) {
        Serial.println("[AUDIO] ERROR: I2S TX init failed");
        return false;
    }

    g_PrefsReady = g_Prefs.begin("vumix", false);
    g_Loading = true;
    float   gain  = g_PrefsReady ? g_Prefs.getFloat("gain", MIC_GAIN_DEFAULT_DB) : MIC_GAIN_DEFAULT_DB;
    uint8_t noise = g_PrefsReady ? g_Prefs.getUChar("noise", VU_NOISE_DEFAULT_PCT) : VU_NOISE_DEFAULT_PCT;
    uint8_t vol   = g_PrefsReady ? g_Prefs.getUChar("vol", VU_VOLUME_DEFAULT) : VU_VOLUME_DEFAULT;
    g_Loading = false;

    AudioPipeline_SetMicGainDb(gain);
    AudioPipeline_SetNoisePercent(noise);
    AudioPipeline_SetVolume(vol);

    Serial.println("[AUDIO] Ready: PDM 32k -> 8k DAC, ES8388 slave, ASDOUT tri-stated");
    return true;
}

void AudioPipeline_Start(void) {
    if (!g_AudioTaskHandle) {
        xTaskCreatePinnedToCore(
            AudioTask,
            "AudioTask",
            8192,
            NULL,
            5,
            &g_AudioTaskHandle,
            AUDIO_TASK_CORE);
    }
}

void AudioPipeline_SetVolume(uint8_t volume) {
    g_Volume = (volume > 100) ? 100 : volume;
    if (g_pES8388) {
        g_pES8388->setDACVolume(g_IsMuted ? 0 : g_Volume);
    }
    if (g_PrefsReady && !g_Loading) {
        g_Prefs.putUChar("vol", g_Volume);
    }
}

uint8_t AudioPipeline_GetVolume(void) {
    return g_Volume;
}

void AudioPipeline_VolumeUp(void) {
    if (g_IsMuted) g_IsMuted = false;
    const int next = (int)g_Volume + VU_VOLUME_STEP;
    AudioPipeline_SetVolume((next > 100) ? 100 : (uint8_t)next);
}

void AudioPipeline_VolumeDown(void) {
    if (g_IsMuted) g_IsMuted = false;
    const int next = (int)g_Volume - VU_VOLUME_STEP;
    AudioPipeline_SetVolume((next < 0) ? 0 : (uint8_t)next);
}

void AudioPipeline_SetMute(bool mute) {
    g_IsMuted = mute;
    AudioPipeline_SetVolume(g_Volume);
}

bool AudioPipeline_GetMute(void) {
    return g_IsMuted;
}

void AudioPipeline_ToggleMute(void) {
    AudioPipeline_SetMute(!g_IsMuted);
}

void AudioPipeline_SetMicGainDb(float dB) {
    VuMix_SetGainDb(dB);
    if (g_PrefsReady && !g_Loading) {
        g_Prefs.putFloat("gain", VuMix_GetGainDb());
    }
}

float AudioPipeline_GetMicGainDb(void) {
    return VuMix_GetGainDb();
}

void AudioPipeline_SetNoisePercent(uint8_t pct) {
    VuMix_SetNoisePercent(pct);
    if (g_PrefsReady && !g_Loading) {
        g_Prefs.putUChar("noise", VuMix_GetNoisePercent());
    }
}

uint8_t AudioPipeline_GetNoisePercent(void) {
    return VuMix_GetNoisePercent();
}

void AudioPipeline_GetMeters(VuMeters* out) {
    VuMix_GetMeters(out);
}

void AudioPipeline_GetScope(int16_t* outL, int16_t* outR, size_t frames) {
    VuMix_GetScope(outL, outR, frames);
}

void AudioPipeline_GetDebugCounters(AudioDebugCounters* out) {
    if (!out) return;
    out->pdmReads    = g_PdmReads;
    out->pdmTimeouts = g_PdmTimeouts;
    out->txWrites    = g_TxWrites;
    out->txTimeouts  = g_TxTimeouts;
}

void AudioPipeline_UpdateLEDs(void) {
    static uint32_t lastUpdate = 0;
    static uint32_t last0 = 0xFFFFFFFF;
    static uint32_t last1 = 0xFFFFFFFF;
    static uint32_t last2 = 0xFFFFFFFF;

    const uint32_t now = millis();
    if (now - lastUpdate < 60) return;
    lastUpdate = now;

    VuMeters m;
    VuMix_GetMeters(&m);
    const float peak = fmaxf(m.peakL_dB, m.peakR_dB);

    uint32_t c0 = 0x004400;
    if (g_IsMuted) {
        c0 = 0x330000;
    } else if (m.adcClip || peak > -1.0f) {
        c0 = 0xFF0000;
    } else if (peak > -6.0f) {
        c0 = 0xFF8800;
    }

    const uint32_t c1 = (VuMix_GetNoisePercent() > 0) ? 0x002244 : 0x000000;
    const uint32_t c2 = 0x001133;

    if (c0 != last0) { g_AudioDevice.setRGBLED(0, c0); last0 = c0; }
    if (c1 != last1) { g_AudioDevice.setRGBLED(1, c1); last1 = c1; }
    if (c2 != last2) { g_AudioDevice.setRGBLED(2, c2); last2 = c2; }
}
