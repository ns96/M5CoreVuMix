/*
 * VuMix.cpp
 * DC blocking, digital mic gain, pink stereo noise, soft limiting, metering
 * and a small stereo scope ring buffer.
 */

#include "VuMix.h"
#include <Arduino.h>
#include <math.h>
#include <string.h>
#include <esp_system.h>

static float    s_fs        = SAMPLE_RATE;
static float    s_dcX1      = 0.0f;
static float    s_dcY1      = 0.0f;
static float    s_gainDb    = MIC_GAIN_DEFAULT_DB;
static float    s_gainTarget = 1.0f;
static float    s_gainLin   = 1.0f;
static uint8_t  s_noisePctSetting = VU_NOISE_DEFAULT_PCT;
static float    s_noisePct  = VU_NOISE_DEFAULT_PCT / 100.0f;
static float    s_noiseTarget = VU_NOISE_DEFAULT_PCT / 100.0f;
static uint32_t s_rng       = 0x9E3779B9u;
static float    s_p0        = 0.0f;
static float    s_p1        = 0.0f;
static float    s_p2        = 0.0f;
static float    s_envSq     = 0.0f;
static float    s_blockPeakL = 0.0f;
static float    s_blockPeakR = 0.0f;
static float    s_holdL     = 0.0f;
static float    s_holdR     = 0.0f;
static float    s_rmsMono   = 0.0f;
static float    s_rmsL      = 0.0f;
static float    s_rmsR      = 0.0f;
static uint32_t s_clipUntil = 0;
static float    s_cpu       = 0.0f;

static int16_t s_scopeL[SCOPE_FRAMES];
static int16_t s_scopeR[SCOPE_FRAMES];
static volatile uint32_t s_scopeIdx = 0;

static float softClip(float v) {
    const float T = 0.891f; // -1 dBFS
    const float a = fabsf(v);
    if (a <= T) return v;
    const float c = (a - T) / (1.0f - T);
    return copysignf(T + (1.0f - T) * tanhf(c), v);
}

void VuMix_Init(float sampleRate) {
    s_fs = sampleRate;
    s_rng = esp_random() | 1u;
    s_gainTarget = powf(10.0f, s_gainDb / 20.0f);
    s_gainLin = s_gainTarget;
    s_noisePct = s_noisePctSetting / 100.0f;
    s_noiseTarget = s_noisePct;
    VuMix_Reset();
}

void VuMix_Reset(void) {
    s_dcX1 = s_dcY1 = 0.0f;
    s_p0 = s_p1 = s_p2 = 0.0f;
    s_envSq = 0.0f;
    s_blockPeakL = s_blockPeakR = 0.0f;
    s_holdL = s_holdR = 0.0f;
    s_rmsMono = s_rmsL = s_rmsR = 0.0f;
    s_clipUntil = 0;
    s_scopeIdx = 0;
    memset(s_scopeL, 0, sizeof(s_scopeL));
    memset(s_scopeR, 0, sizeof(s_scopeR));
}

void VuMix_Process(const float* mono, int32_t* outStereo, size_t frames) {
    if (!mono || !outStereo || frames == 0) return;

    const float dcR    = expf(-2.0f * 3.14159265f * 20.0f / s_fs);
    const float gainC  = 1.0f - expf(-1.0f / (0.010f * s_fs));
    const float envC   = 1.0f - expf(-1.0f / (0.300f * s_fs));
    const float noiseC = 1.0f - expf(-1.0f / (0.050f * s_fs));

    for (size_t i = 0; i < frames; ++i) {
        float x = mono[i];

        // Acoustic/ADC clip detection before the DC blocker and gain
        if (fabsf(x) > 0.98f) {
            s_clipUntil = millis() + 1000;
        }

        // DC blocker (about 20 Hz)
        float y = x - s_dcX1 + dcR * s_dcY1;
        s_dcX1 = x;
        s_dcY1 = y;
        x = y;

        // Smoothed digital mic gain
        s_gainLin += (s_gainTarget - s_gainLin) * gainC;
        x *= s_gainLin;

        // RMS envelope (~300 ms)
        s_envSq += (x * x - s_envSq) * envC;
        const float env = sqrtf(fmaxf(s_envSq, 0.0f));

        // Smoothed noise amount
        s_noisePct += (s_noiseTarget - s_noisePct) * noiseC;

        // xorshift32 white noise
        s_rng ^= s_rng << 13;
        s_rng ^= s_rng >> 17;
        s_rng ^= s_rng << 5;
        const float white = (int32_t)s_rng * (1.0f / 2147483648.0f);

        // Paul Kellet pink filter
        s_p0 = 0.99765f * s_p0 + white * 0.0990460f;
        s_p1 = 0.96300f * s_p1 + white * 0.2965164f;
        s_p2 = 0.57000f * s_p2 + white * 1.0526913f;
        const float pink = (s_p0 + s_p1 + s_p2 + white * 0.1848f) * 0.25f;

        const float n = pink * env * s_noisePct * VU_NOISE_K;

        float l = x + 0.5f * n;
        float r = x + n;

        if (fabsf(l) > 1.0f || fabsf(r) > 1.0f) {
            s_clipUntil = millis() + 1000;
        }

        l = softClip(l);
        r = softClip(r);

        const float al = fabsf(l);
        const float ar = fabsf(r);
        if (al > s_blockPeakL) s_blockPeakL = al;
        if (ar > s_blockPeakR) s_blockPeakR = ar;

        const int16_t sl = (int16_t)(l * 32767.0f);
        const int16_t sr = (int16_t)(r * 32767.0f);
        const uint32_t idx = s_scopeIdx;
        s_scopeL[idx & (SCOPE_FRAMES - 1)] = sl;
        s_scopeR[idx & (SCOPE_FRAMES - 1)] = sr;
        s_scopeIdx = idx + 1;

        outStereo[i * 2]     = (int32_t)(l * 2147483000.0f);
        outStereo[i * 2 + 1] = (int32_t)(r * 2147483000.0f);
    }

    // Peak hold for the UI meters
    s_holdL = fmaxf(s_blockPeakL, s_holdL * 0.90f);
    s_holdR = fmaxf(s_blockPeakR, s_holdR * 0.90f);
    s_blockPeakL = 0.0f;
    s_blockPeakR = 0.0f;

    s_rmsMono = sqrtf(fmaxf(s_envSq, 0.0f));
    const float p = (s_noisePctSetting / 100.0f) * VU_NOISE_K;
    s_rmsL = s_rmsMono * sqrtf(1.0f + 0.25f * p * p);
    s_rmsR = s_rmsMono * sqrtf(1.0f + p * p);
}

void VuMix_SetGainDb(float dB) {
    if (dB < MIC_GAIN_MIN_DB) dB = MIC_GAIN_MIN_DB;
    if (dB > MIC_GAIN_MAX_DB) dB = MIC_GAIN_MAX_DB;
    s_gainDb = dB;
    s_gainTarget = powf(10.0f, dB / 20.0f);
}

float VuMix_GetGainDb(void) {
    return s_gainDb;
}

void VuMix_SetNoisePercent(uint8_t pct) {
    if (pct > 100) pct = 100;
    s_noisePctSetting = pct;
    s_noiseTarget = pct / 100.0f;
}

uint8_t VuMix_GetNoisePercent(void) {
    return s_noisePctSetting;
}

void VuMix_GetMeters(VuMeters* out) {
    if (!out) return;
    out->peakL_dB = 20.0f * log10f(fmaxf(s_holdL, 1e-6f));
    out->peakR_dB = 20.0f * log10f(fmaxf(s_holdR, 1e-6f));
    out->rmsL_dB  = 20.0f * log10f(fmaxf(s_rmsL, 1e-6f));
    out->rmsR_dB  = 20.0f * log10f(fmaxf(s_rmsR, 1e-6f));
    const float p = (s_noisePctSetting / 100.0f) * VU_NOISE_K;
    out->noiseBoostR_dB = 20.0f * log10f(sqrtf(1.0f + p * p));
    out->adcClip = (millis() < s_clipUntil);
    out->dacClip = out->adcClip;
    out->cpuPercent = s_cpu;
}

void VuMix_GetScope(int16_t* outL, int16_t* outR, size_t frames) {
    if (!outL || !outR) return;
    if (frames > SCOPE_FRAMES) frames = SCOPE_FRAMES;
    const uint32_t end = s_scopeIdx;
    for (size_t i = 0; i < frames; ++i) {
        const uint32_t idx = (end - frames + i) & (SCOPE_FRAMES - 1);
        outL[i] = s_scopeL[idx];
        outR[i] = s_scopeR[idx];
    }
}

void VuMix_SetCpuLoad(float pct) {
    s_cpu = pct;
}
