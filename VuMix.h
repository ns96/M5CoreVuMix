/*
 * VuMix.h
 * Mono room-noise signal -> stereo VU-meter drive signal.
 *
 * The built-in mic is mono. To make two vintage VU meters move differently,
 * a filtered random side signal is added asymmetrically:
 *   L = x + 0.5 * noise
 *   R = x + 1.0 * noise
 * At 0% noise the two channels are identical.
 */

#ifndef VU_MIX_H
#define VU_MIX_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "Config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float peakL_dB;
    float peakR_dB;
    float rmsL_dB;
    float rmsR_dB;
    float noiseBoostR_dB;
    bool  adcClip;
    bool  dacClip;
    float cpuPercent;
} VuMeters;

void VuMix_Init(float sampleRate);
void VuMix_Reset(void);
void VuMix_Process(const float* mono, int32_t* outStereo, size_t frames);

void    VuMix_SetGainDb(float dB);
float   VuMix_GetGainDb(void);
void    VuMix_SetNoisePercent(uint8_t pct);
uint8_t VuMix_GetNoisePercent(void);

void VuMix_GetMeters(VuMeters* out);
void VuMix_GetScope(int16_t* outL, int16_t* outR, size_t frames);
void VuMix_SetCpuLoad(float pct);

#ifdef __cplusplus
}
#endif

#endif // VU_MIX_H
