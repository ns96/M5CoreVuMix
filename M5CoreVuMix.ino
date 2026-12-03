/*
 * M5CoreVuMix.ino
 * Room-noise VU meter driver for vintage audio equipment.
 *
 * Core2 built-in PDM mic -> ESP32 I2S RX -> software PDM decimator ->
 * digital gain + stereo noise simulation -> ES8388 DAC -> Module Audio
 * headphone jack.
 *
 * REQUIRED HARDWARE:
 *   - M5GO Bottom2 (or equivalent) so the built-in mic stays connected while
 *     the Module Audio is stacked. The stock Core2 battery bottom carries the
 *     mic and must be removed to stack modules.
 *   - Module Audio A/B selector (S1) in position B: MCLK=G19, BCLK=G0.
 *   - Module Audio CH2 (TRRS) to the vintage receiver's AUX / TAPE input.
 */

#include "Config.h"
#include "AudioPipeline.h"
#include "DisplayUI.h"
#include <Arduino.h>
#include <M5Unified.h>
#include <math.h>

static void Buzz(uint8_t strength, uint16_t ms) {
    M5.Power.setVibration(strength);
    delay(ms);
    M5.Power.setVibration(0);
}

void setup() {
    auto cfg = M5.config();
    cfg.internal_spk = false; // Module Audio owns the output
    cfg.internal_mic = false; // we drive the PDM mic manually through I2S RX
    cfg.external_spk = 0;
    M5.begin(cfg);

    // Keep the internal NS4168 speaker amplifier quiet. G12 is its BCLK.
    // Do not touch G0 or G34: they are the mic clock/data and the I2S bus.
    pinMode(12, OUTPUT);
    digitalWrite(12, LOW);

    Serial.begin(115200);
    delay(150);

    Serial.println();
    Serial.println("==============================================");
    Serial.printf("  %s %s\n", APP_FIRMWARE_NAME, APP_FIRMWARE_VERSION);
    Serial.println("  Core2 PDM mic -> Module Audio ES8388");
    Serial.println("  Module Audio switch: A (Core2 default)");
    Serial.println("==============================================");

    switch (M5.Power.getType()) {
        case m5::Power_Class::pmic_axp192:
            Serial.println("[POWER] AXP192: disabling internal speaker amp");
            M5.Power.Axp192.setGPIO2(false);
            break;
        case m5::Power_Class::pmic_axp2101:
            Serial.println("[POWER] AXP2101: disabling internal speaker rail");
            M5.Power.Axp2101.setALDO3(0);
            break;
        default:
            Serial.println("[POWER] Power IC initialized");
            break;
    }

    Serial.println("[UI] Initializing 320x240 touch UI...");
    DisplayUI_Init();

    Serial.println("[AUDIO] Initializing PDM mic + ES8388 DAC...");
    if (!AudioPipeline_Init()) {
        Serial.println("[AUDIO] FATAL: audio pipeline init failed");
    }

    Serial.println("[AUDIO] Starting real-time audio task...");
    AudioPipeline_Start();

    Serial.println("[SYSTEM] Ready. Speak/clap near the Core2 mic.");
}

void loop() {
    M5.update();

    auto touch = M5.Touch.getDetail();
    if (touch.wasPressed()) {
        DisplayUI_HandleTouch(touch.x, touch.y);
    }

    if (M5.BtnA.wasClicked() || M5.BtnA.wasHold()) {
        AudioPipeline_VolumeDown();
        Buzz(40, 15);
    }

    if (M5.BtnB.wasClicked()) {
        AudioPipeline_ToggleMute();
        Buzz(60, 20);
    }

    if (M5.BtnC.wasClicked() || M5.BtnC.wasHold()) {
        AudioPipeline_VolumeUp();
        Buzz(40, 15);
    }

    AudioPipeline_UpdateLEDs();
    DisplayUI_Update();

#if VU_DEBUG_SERIAL
    static uint32_t lastLog = 0;
    const uint32_t now = millis();
    if (now - lastLog >= 5000) {
        lastLog = now;
        VuMeters m;
        AudioPipeline_GetMeters(&m);
        AudioDebugCounters dbg;
        AudioPipeline_GetDebugCounters(&dbg);
        Serial.printf("[VU] PEAK L %6.1f R %6.1f | RMS L %6.1f R %6.1f | %s | CPU %4.1f%% | G %+d dB | N %u%% | V %u | PDM r%lu t%lu | TX w%lu t%lu\n",
                      m.peakL_dB, m.peakR_dB,
                      m.rmsL_dB, m.rmsR_dB,
                      m.adcClip ? "CLIP" : "ok",
                      m.cpuPercent,
                      (int)lroundf(AudioPipeline_GetMicGainDb()),
                      (unsigned)AudioPipeline_GetNoisePercent(),
                      (unsigned)AudioPipeline_GetVolume(),
                      (unsigned long)dbg.pdmReads, (unsigned long)dbg.pdmTimeouts,
                      (unsigned long)dbg.txWrites, (unsigned long)dbg.txTimeouts);
    }
#endif

    vTaskDelay(10 / portTICK_PERIOD_MS);
}
