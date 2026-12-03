/*
 * AudioPipeline.h
 * I2S + ES8388 + PDM-capture audio engine for M5CoreVuMix.
 */

#ifndef AUDIO_PIPELINE_H
#define AUDIO_PIPELINE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "Config.h"
#include "VuMix.h"

#ifdef __cplusplus
extern "C" {
#endif

bool AudioPipeline_Init(void);
void AudioPipeline_Start(void);

void    AudioPipeline_SetVolume(uint8_t volume);
uint8_t AudioPipeline_GetVolume(void);
void    AudioPipeline_VolumeUp(void);
void    AudioPipeline_VolumeDown(void);

void AudioPipeline_SetMute(bool mute);
bool AudioPipeline_GetMute(void);
void AudioPipeline_ToggleMute(void);

void  AudioPipeline_SetMicGainDb(float dB);
float AudioPipeline_GetMicGainDb(void);
void  AudioPipeline_SetNoisePercent(uint8_t pct);
uint8_t AudioPipeline_GetNoisePercent(void);

void AudioPipeline_GetMeters(VuMeters* out);
void AudioPipeline_GetScope(int16_t* outL, int16_t* outR, size_t frames);
void AudioPipeline_UpdateLEDs(void);

typedef struct {
    uint32_t pdmReads;
    uint32_t pdmTimeouts;
    uint32_t txWrites;
    uint32_t txTimeouts;
} AudioDebugCounters;

void AudioPipeline_GetDebugCounters(AudioDebugCounters* out);

#ifdef __cplusplus
}
#endif

#endif // AUDIO_PIPELINE_H
