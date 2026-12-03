/*
 * DisplayUI.cpp
 * Flicker-free 320x240 UI:
 *   - header (CPU, battery, mode, volume/mute)
 *   - dual-lane live waveform (L cyan, R amber)
 *   - MIC GAIN card (-3 / +3 dB touch zones)
 *   - STEREO NOISE card (OFF / 10 / 20 / 30 touch segments)
 *   - hardware button guide
 */

#include "Config.h"
#include "DisplayUI.h"
#include "AudioPipeline.h"
#include "VuMix.h"
#include <Arduino.h>
#include <M5Unified.h>
#include <math.h>
#include <stdio.h>

#define COLOR_BG            0x0000
#define COLOR_HEADER_BG     0x10A2
#define COLOR_PANEL_BG      0x0841
#define COLOR_PANEL_BORDER  0x2124
#define COLOR_TEXT_MUTED    0x7BEF
#define COLOR_TEXT_LABEL    0xAD55
#define COLOR_TEXT_VALUE    0xFFFF
#define COLOR_CYAN          0x07FF
#define COLOR_GREEN         0x07E0
#define COLOR_AMBER         0xFEA0
#define COLOR_RED           0xF800

static M5Canvas g_Canvas;
static bool     g_CanvasCreated = false;
static uint32_t g_LastUiUpdate = 0;

static int16_t s_ScopeL[SCOPE_FRAMES];
static int16_t s_ScopeR[SCOPE_FRAMES];

static void DrawHeader(void);
static void DrawScope(void);
static void DrawControls(void);
static void DrawGuide(void);

void DisplayUI_Init(void) {
    // Core2 panel native orientation is 320x240 landscape (rotation 0).
    M5.Display.setRotation(0);

    if (!g_CanvasCreated) {
        g_Canvas.setColorDepth(16);
        if (psramFound()) {
            g_Canvas.setPsram(true);
        }
        g_Canvas.createSprite(SCREEN_WIDTH, SCREEN_HEIGHT);
        g_CanvasCreated = true;
    }

    DisplayUI_Update();
}

void DisplayUI_Update(void) {
    const uint32_t now = millis();
    if (now - g_LastUiUpdate < 33) return;
    g_LastUiUpdate = now;

    if (!g_CanvasCreated) return;

    g_Canvas.fillScreen(COLOR_BG);
    DrawHeader();
    DrawScope();
    DrawControls();
    DrawGuide();
    g_Canvas.pushSprite(&M5.Display, 0, 0);
}

static void DrawHeader(void) {
    g_Canvas.fillRect(0, 0, SCREEN_WIDTH, 24, COLOR_HEADER_BG);
    g_Canvas.drawFastHLine(0, 24, SCREEN_WIDTH, COLOR_PANEL_BORDER);

    g_Canvas.setTextSize(1);
    g_Canvas.setTextDatum(middle_left);

    g_Canvas.setTextColor(COLOR_CYAN, COLOR_HEADER_BG);
    g_Canvas.drawString("M5CoreVuMix", 8, 12);

    VuMeters m;
    AudioPipeline_GetMeters(&m);

    char buf[24];
    snprintf(buf, sizeof(buf), "CPU:%2.0f%%", m.cpuPercent);
    g_Canvas.setTextColor(m.cpuPercent > 60.0f ? COLOR_AMBER : COLOR_TEXT_LABEL, COLOR_HEADER_BG);
    g_Canvas.drawString(buf, 80, 12);

    static uint32_t lastBatCheck = 0;
    static int32_t cachedBat = 100;
    const uint32_t now = millis();
    if (now - lastBatCheck > 4000 || lastBatCheck == 0) {
        lastBatCheck = now;
        cachedBat = M5.Power.getBatteryLevel();
        if (cachedBat < 0) cachedBat = 0;
        if (cachedBat > 100) cachedBat = 100;
    }
    snprintf(buf, sizeof(buf), "BAT:%d%%", (int)cachedBat);
    g_Canvas.setTextColor(cachedBat < 20 ? COLOR_RED : COLOR_TEXT_LABEL, COLOR_HEADER_BG);
    g_Canvas.drawString(buf, 132, 12);

    g_Canvas.setTextColor(COLOR_TEXT_MUTED, COLOR_HEADER_BG);
    g_Canvas.drawString("PDM 8k", 182, 12);

    g_Canvas.setTextDatum(middle_right);
    if (AudioPipeline_GetMute()) {
        g_Canvas.setTextColor(COLOR_RED, COLOR_HEADER_BG);
        g_Canvas.drawString("MUTE", 314, 12);
    } else {
        snprintf(buf, sizeof(buf), "V:%u", (unsigned)AudioPipeline_GetVolume());
        g_Canvas.setTextColor(COLOR_AMBER, COLOR_HEADER_BG);
        g_Canvas.drawString(buf, 314, 12);
    }
}

static void DrawScope(void) {
    const int16_t panelX = 6;
    const int16_t panelY = 28;
    const int16_t panelW = 308;
    const int16_t panelH = 122;

    g_Canvas.fillRoundRect(panelX, panelY, panelW, panelH, 4, COLOR_PANEL_BG);
    g_Canvas.drawRoundRect(panelX, panelY, panelW, panelH, 4, COLOR_PANEL_BORDER);

    g_Canvas.setTextSize(1);
    g_Canvas.setTextDatum(top_left);
    g_Canvas.setTextColor(COLOR_TEXT_LABEL, COLOR_PANEL_BG);
    g_Canvas.drawString("LIVE WAVEFORM", 14, 32);

    g_Canvas.setTextDatum(top_right);
    g_Canvas.setTextColor(COLOR_TEXT_MUTED, COLOR_PANEL_BG);
    g_Canvas.drawString("128 ms", 306, 32);

    AudioPipeline_GetScope(s_ScopeL, s_ScopeR, SCOPE_FRAMES);

    const int16_t laneX = 26;
    const int16_t laneW = SCOPE_COLUMNS;
    const int16_t centerL = 66;
    const int16_t centerR = 112;
    const int16_t half = 18;

    for (int x = laneX; x <= laneX + laneW; x += 50) {
        g_Canvas.drawFastVLine(x, centerL - half, half * 2, 0x18C3);
        g_Canvas.drawFastVLine(x, centerR - half, half * 2, 0x18C3);
    }
    g_Canvas.drawFastHLine(laneX, centerL, laneW, 0x2945);
    g_Canvas.drawFastHLine(laneX, centerR, laneW, 0x2945);

    g_Canvas.setTextDatum(middle_center);
    g_Canvas.setTextColor(COLOR_CYAN, COLOR_PANEL_BG);
    g_Canvas.drawString("L", 16, centerL);
    g_Canvas.setTextColor(COLOR_AMBER, COLOR_PANEL_BG);
    g_Canvas.drawString("R", 16, centerR);

    for (int c = 0; c < laneW; ++c) {
        size_t a = (size_t)((c * SCOPE_FRAMES) / laneW);
        size_t b = (size_t)(((c + 1) * SCOPE_FRAMES) / laneW);
        if (b <= a) b = a + 1;
        if (b > SCOPE_FRAMES) b = SCOPE_FRAMES;

        int16_t mnL = 32767, mxL = -32768;
        int16_t mnR = 32767, mxR = -32768;
        for (size_t i = a; i < b; ++i) {
            const int16_t vl = s_ScopeL[i];
            const int16_t vr = s_ScopeR[i];
            if (vl < mnL) mnL = vl;
            if (vl > mxL) mxL = vl;
            if (vr < mnR) mnR = vr;
            if (vr > mxR) mxR = vr;
        }

        int16_t y1 = centerL - (int)((float)mxL * half / 32767.0f);
        int16_t y2 = centerL - (int)((float)mnL * half / 32767.0f);
        if (y1 > y2) { const int16_t t = y1; y1 = y2; y2 = t; }
        if (y1 < centerL - half) y1 = centerL - half;
        if (y2 > centerL + half) y2 = centerL + half;
        g_Canvas.drawFastVLine(laneX + c, y1, y2 - y1 + 1, COLOR_CYAN);

        y1 = centerR - (int)((float)mxR * half / 32767.0f);
        y2 = centerR - (int)((float)mnR * half / 32767.0f);
        if (y1 > y2) { const int16_t t = y1; y1 = y2; y2 = t; }
        if (y1 < centerR - half) y1 = centerR - half;
        if (y2 > centerR + half) y2 = centerR + half;
        g_Canvas.drawFastVLine(laneX + c, y1, y2 - y1 + 1, COLOR_AMBER);
    }

    VuMeters m;
    AudioPipeline_GetMeters(&m);
    char buf[64];

    g_Canvas.setTextDatum(top_left);
    g_Canvas.setTextColor(COLOR_TEXT_LABEL, COLOR_PANEL_BG);
    snprintf(buf, sizeof(buf), "PEAK L %6.1f  R %6.1f dBFS", m.peakL_dB, m.peakR_dB);
    g_Canvas.drawString(buf, 14, 132);

    snprintf(buf, sizeof(buf), "RMS  L %6.1f  R %6.1f  CLIP:%s",
             m.rmsL_dB, m.rmsR_dB, m.adcClip ? "YES" : "OK");
    g_Canvas.setTextColor(m.adcClip ? COLOR_RED : COLOR_TEXT_LABEL, COLOR_PANEL_BG);
    g_Canvas.drawString(buf, 14, 141);

    g_Canvas.setTextDatum(top_right);
    g_Canvas.setTextColor(COLOR_TEXT_MUTED, COLOR_PANEL_BG);
    snprintf(buf, sizeof(buf), "LAT %.1fms", AUDIO_ROUNDTRIP_LATENCY_MS);
    g_Canvas.drawString(buf, 306, 141);
}

static void DrawControls(void) {
    const int16_t y = 154;
    const int16_t h = 54;
    char buf[24];

    // ---- MIC GAIN card ----
    g_Canvas.fillRoundRect(6, y, 146, h, 6, COLOR_PANEL_BG);
    g_Canvas.drawRoundRect(6, y, 146, h, 6, COLOR_PANEL_BORDER);

    g_Canvas.setTextSize(1);
    g_Canvas.setTextDatum(top_left);
    g_Canvas.setTextColor(COLOR_TEXT_LABEL, COLOR_PANEL_BG);
    g_Canvas.drawString("MIC GAIN (PDM)", 14, y + 6);

    g_Canvas.setTextDatum(middle_center);
    g_Canvas.setTextSize(2);
    g_Canvas.setTextColor(COLOR_CYAN, COLOR_PANEL_BG);
    snprintf(buf, sizeof(buf), "%+d dB", (int)lroundf(AudioPipeline_GetMicGainDb()));
    g_Canvas.drawString(buf, 79, y + 26);

    g_Canvas.setTextSize(1);
    g_Canvas.fillRoundRect(14, y + 38, 58, 14, 3, 0x10A2);
    g_Canvas.drawRoundRect(14, y + 38, 58, 14, 3, COLOR_PANEL_BORDER);
    g_Canvas.fillRoundRect(86, y + 38, 58, 14, 3, 0x10A2);
    g_Canvas.drawRoundRect(86, y + 38, 58, 14, 3, COLOR_PANEL_BORDER);
    g_Canvas.setTextColor(COLOR_TEXT_VALUE, 0x10A2);
    g_Canvas.drawString("-3", 43, y + 45);
    g_Canvas.drawString("+3", 115, y + 45);

    // ---- STEREO NOISE card ----
    g_Canvas.fillRoundRect(158, y, 156, h, 6, COLOR_PANEL_BG);
    g_Canvas.drawRoundRect(158, y, 156, h, 6, COLOR_PANEL_BORDER);

    g_Canvas.setTextDatum(top_left);
    g_Canvas.setTextColor(COLOR_TEXT_LABEL, COLOR_PANEL_BG);
    g_Canvas.drawString("STEREO NOISE", 166, y + 6);

    g_Canvas.setTextDatum(middle_center);
    g_Canvas.setTextSize(2);
    g_Canvas.setTextColor(COLOR_AMBER, COLOR_PANEL_BG);
    snprintf(buf, sizeof(buf), "%u%%", (unsigned)AudioPipeline_GetNoisePercent());
    g_Canvas.drawString(buf, 216, y + 26);

    g_Canvas.setTextSize(1);
    g_Canvas.setTextColor(COLOR_TEXT_MUTED, COLOR_PANEL_BG);
    VuMeters m;
    AudioPipeline_GetMeters(&m);
    snprintf(buf, sizeof(buf), "R %+.1f dB", m.noiseBoostR_dB);
    g_Canvas.drawString(buf, 276, y + 27);

    static const int16_t segX[4] = {164, 201, 238, 275};
    static const int16_t segW[4] = {35, 35, 35, 35};
    static const uint8_t presets[4] = {0, 10, 20, 30};
    const uint8_t current = AudioPipeline_GetNoisePercent();

    for (int i = 0; i < 4; ++i) {
        const bool active = (current == presets[i]);
        const uint16_t fill = active ? 0x3200 : 0x10A2;
        const uint16_t border = active ? COLOR_AMBER : COLOR_PANEL_BORDER;
        g_Canvas.fillRoundRect(segX[i], y + 38, segW[i], 14, 3, fill);
        g_Canvas.drawRoundRect(segX[i], y + 38, segW[i], 14, 3, border);
        g_Canvas.setTextColor(active ? COLOR_AMBER : COLOR_TEXT_MUTED, fill);
        snprintf(buf, sizeof(buf), "%u", (unsigned)presets[i]);
        g_Canvas.drawString(buf, segX[i] + segW[i] / 2, y + 45);
    }
}

static void DrawGuide(void) {
    const int16_t y = 212;
    g_Canvas.fillRect(0, y, SCREEN_WIDTH, 28, 0x0821);
    g_Canvas.drawFastHLine(0, y, SCREEN_WIDTH, COLOR_PANEL_BORDER);

    g_Canvas.setTextDatum(middle_center);
    g_Canvas.setTextSize(1);
    g_Canvas.setTextColor(COLOR_TEXT_LABEL, 0x0821);
    g_Canvas.drawString("[< VOL-] BtnA", 54, y + 14);
    g_Canvas.drawString("[* MUTE] BtnB", 160, y + 14);
    g_Canvas.drawString("[VOL+ >] BtnC", 266, y + 14);
}

bool DisplayUI_HandleTouch(int16_t touchX, int16_t touchY) {
    static uint32_t lastTouch = 0;
    const uint32_t now = millis();
    if (now - lastTouch < 200) return false;

    if (touchY < 150 || touchY > 210) return false;

    if (touchX >= 6 && touchX <= 152) {
        float gain = AudioPipeline_GetMicGainDb();
        gain += (touchX < 79) ? -MIC_GAIN_STEP_DB : MIC_GAIN_STEP_DB;
        AudioPipeline_SetMicGainDb(gain);
    } else if (touchX >= 158 && touchX <= 314) {
        static const uint8_t presets[4] = {0, 10, 20, 30};
        int idx = (touchX - 158) / 39;
        if (idx < 0) idx = 0;
        if (idx > 3) idx = 3;
        AudioPipeline_SetNoisePercent(presets[idx]);
    } else {
        return false;
    }

    lastTouch = now;
    M5.Power.setVibration(60);
    delay(15);
    M5.Power.setVibration(0);

    g_LastUiUpdate = 0;
    DisplayUI_Update();
    return true;
}
