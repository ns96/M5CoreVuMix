# M5CoreVuMix

**Room-noise stereo signal generator for driving the VU meters of vintage audio equipment.**

M5CoreVuMix turns an M5Stack Core2 into a small "room ambience" source: the built-in PDM
microphone picks up room noise, a real-time DSP chain applies mic gain, synthesises a
slightly decorrelated stereo signal, and the result is sent to the headphone jack of an
M5 Module Audio (ES8388). The two channels drive the left/right VU meters of a vintage
receiver or amplifier so they move independently instead of sitting perfectly still.

The on-device UI shows a live dual-lane waveform and provides touch controls for mic gain
and stereo noise amount.

> **Status:** verified on a Core2 + Module Audio. PDM microphone reads and I2S DAC writes
> run with zero timeouts at ~2 % CPU. The Module Audio A/B switch must be in **position A**
> (the Core2 default).

---

## Features

- Built-in PDM microphone input (no external mic required).
- Selectable mic gain from **−24 dB to +60 dB** in 3 dB steps.
- Stereo simulation by adding filtered random noise asymmetrically:
  - `L = x + 0.5 · noise`
  - `R = x + 1.0 · noise`
  - Presets: **OFF / 10 % / 20 % / 30 %**.
- Live dual-lane waveform display (L cyan, R amber).
- Peak / RMS dBFS readouts, clip indicator and latency display.
- Soft limiter at −1 dBFS to protect the DAC and downstream equipment.
- 20 Hz DC blocker so VU meters do not sit with an offset.
- Touch UI plus the Core2 hardware buttons:
  - **BtnA** volume down, **BtnB** mute, **BtnC** volume up.
- Settings (gain, noise, volume) persist in NVS across reboots.
- Module Audio RGB LEDs show signal/clip status and active noise mode.

---

## Hardware

| Part | Notes |
|---|---|
| **M5Stack Core2** | ESP32-D0WDQ6-V3, 16 MB flash, 8 MB PSRAM |
| **M5GO Bottom2** (or equivalent) | Keeps the built-in PDM mic connected while stacking modules. The stock Core2 battery bottom contains the mic and must be removed to stack modules. |
| **M5 Module Audio (ES8388)** | Headphone output on the **CH2 TRRS** jack |

### Module Audio setup

- Leave the **A/B selector (S1) in position A** (Core2 default).
- Connect the vintage receiver to **CH2 TRRS** and select **AUX** or **TAPE MONITOR**.
- The Module Audio CH1/CH2 microphone inputs are **not** used; the firmware disables the
  module mic path (`AUDIO_MIC_CLOSE`).
- Set the receiver input level so its VU meters read around 0 VU at normal room noise, then
  use the on-screen mic gain to keep peaks below +3 VU.

### Pinout / clocking

```
                     M5Stack Core2
   ┌──────────────────────────────────────────────────────────┐
   │                                                          │
   │  G0  ── 2.048 MHz PDM clock ──► built-in PDM mic         │
   │        └──────────────────────► ES8388 MCLK              │
   │                                                          │
   │  G34 ◄── PDM mic data ───────  (ES8388 ASDOUT Hi-Z)     │
   │                                                          │
   │  G19 ── 512 kHz BCLK ────────► ES8388 SCLK              │
   │  G27 ── 8 kHz LRCK ──────────► ES8388 LRCK              │
   │  G2  ── 32-bit DAC data ─────► ES8388 SDIN              │
   │                                                          │
   │  G21/G22 ── I2C ─────────────► ES8388 + STM32           │
   └──────────────────────────────────────────────────────────┘
```

| Signal | GPIO | Direction |
|---|---:|---|
| PDM clock / ES8388 MCLK | **G0** | ESP32 → mic + codec |
| PDM data | **G34** | mic → ESP32 |
| I2S BCLK / ES8388 SCLK | **G19** | ESP32 → codec |
| I2S LRCK / ES8388 LRCK | **G27** | ESP32 → codec |
| I2S DAC data | **G2** | ESP32 → codec |
| I2C SDA / SCL | **G21 / G22** | bidirectional |

**Why 8 kHz?** The original ESP32 can only output I2S MCLK on GPIO0. The built-in PDM mic
also needs GPIO0 as its clock, so the firmware uses I2S0 **PDM RX** at 32 kHz
(2.048 MHz PDM clock) and shares that same 2.048 MHz clock with the ES8388 as MCLK.
The ES8388 runs at 8 kHz with a 256 fs MCLK, and the ESP32 I2S1 transmitter supplies
512 kHz BCLK / 8 kHz LRCK to the codec. This yields a 4 kHz audio bandwidth, which is
plenty for VU-meter drive and avoids any pin or clock-domain conflict.

The ES8388 stays in **I2S slave mode** because its `TRI` bit (register `0x0B` bit 2)
tri-states `ASDOUT` — required to let the PDM mic own G34 — and also makes the codec's
clock pins inputs.

---

## Signal chain

```
Built-in PDM mic
   │
   ▼
I2S0 PDM RX, 32 kHz mono
   │  4-tap boxcar: 32 kHz → 8 kHz
   ▼
8 kHz mono PCM
   │
   ├─ 20 Hz DC blocker
   ├─ smoothed digital mic gain
   ├─ RMS envelope follower (300 ms)
   │
   ├─ pink noise × envelope × preset
   ▼
L = x + 0.5·noise
R = x + 1.0·noise
   │
   ▼
soft limiter (−1 dBFS)
   │
   ▼
I2S1 TX, 8 kHz / 32-bit stereo
   │
   ▼
ES8388 DAC → CH2 headphone jack → vintage receiver AUX/TAPE input
```

The asymmetric noise is intentional: identical L/R signals would leave both VU meters at
the same reading. Adding more noise to the right channel makes the meters deflect
differently while keeping the signal mostly mono-compatible. At 0 % noise both channels
are bit-identical.

---

## UI

```
+--------------------------------------------------------------+
| M5CoreVuMix  CPU:06%  BAT:87%  PDM 8k              VOL:65     |
+--------------------------------------------------------------+
| LIVE WAVEFORM                                   128 ms       |
| +----------------------------------------------------------+ |
| | L  __.-'''-.__      __.-'''-.__      __.-'''-.__         | |
| |    '----------'--------'----------'--------'----------    | |
| | R  __.-''''-.__    __.-''''-.__    __.-''''-.__          | |
| |    '-----------'------'-----------'------'-----------     | |
| +----------------------------------------------------------+ |
|   PEAK L -14.2 dBFS  R -11.8 dBFS        CLIP: OK            |
|   RMS  L -22.1 dBFS  R -20.4 dBFS        LAT: 8.0 ms         |
+--------------------------------------------------------------+
| +--------------------------+  +----------------------------+ |
| | MIC GAIN (PDM)           |  | STEREO NOISE               | |
| |        +30 dB            |  |        20 %   R +1.4 dB    | |
| |  [  -3  ]    [  +3  ]    |  |  [OFF] [10] [20] [30]      | |
| +--------------------------+  +----------------------------+ |
+--------------------------------------------------------------+
|  [< VOL-] BtnA        [* MUTE] BtnB        [VOL+ >] BtnC      |
+--------------------------------------------------------------+
```

- **MIC GAIN card**: tap the left half for −3 dB, the right half for +3 dB.
  Range: −24 dB … +60 dB. The built-in PDM mic has no ES8388 PGA; this is digital gain.
- **STEREO NOISE card**: tap OFF / 10 / 20 / 30. The card shows the approximate boost
  added to the right channel.
- **BtnA / BtnC**: output volume in 5 % steps.
- **BtnB**: mute / unmute.

The display uses native landscape rotation 0. If your unit appears upside down, change
`M5.Display.setRotation(0)` to `2` in `DisplayUI.cpp`.

---

## Build

### Arduino IDE

1. Install **M5Unified** (which brings M5GFX).
2. Install the **Module-Audio** library (`audio_i2c.hpp`, `es8388.hpp`).
3. Select board **M5Stack → M5Core2**.
4. Use the default board options: 16 MB flash, PSRAM enabled, 240 MHz.
5. Open `M5CoreVuMix.ino` and upload to COM8.

### Arduino CLI

```bash
arduino-cli compile --fqbn esp32:esp32:m5stack_core2 M5CoreVuMix
arduino-cli upload -p COM8 --fqbn esp32:esp32:m5stack_core2 M5CoreVuMix
```

The Arduino IDE 2 bundled CLI also works:

```powershell
& "C:\Program Files\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe" `
    compile --fqbn esp32:esp32:m5stack_core2 M5CoreVuMix
```

---

## Serial diagnostics

Open the serial monitor at **115200 baud**. Every 5 seconds the firmware prints:

```
[VU] PEAK L -14.2 R -11.8 | RMS L -22.1 R -20.4 | ok | CPU 1.8% | G +30 dB | N 20% | V 70 | PDM r1154 t0 | TX w1153 t0
```

| Field | Meaning |
|---|---|
| `PDM r… t…` | PDM RX reads and timeouts. `t0` means the mic is delivering data. |
| `TX w… t…` | I2S DAC writes and timeouts. `t0` means the codec is consuming data. |
| `CPU` | DSP + PDM downmix load. |
| `G`, `N`, `V` | Current mic gain, noise preset and volume. |

---

## Troubleshooting

| Symptom | Check |
|---|---|
| No mic level, PDM timeouts | The M5GO Bottom2 (or equivalent mic bottom) must be attached. The stock Core2 battery bottom is removed when stacking modules. |
| No audio, TX timeouts | Module Audio A/B switch must be in position **A**. Verify ES8388 is detected on I2C (`0x10`) and the STM32 at `0x33`. |
| Screen is sideways | The panel must use landscape rotation `0`. |
| Screen is upside down | Change `setRotation(0)` to `setRotation(2)` in `DisplayUI.cpp`. |
| Meters barely move | Increase MIC GAIN or the receiver input level. The built-in mic is quiet at normal room-noise levels. |
| Meters pinned / CLIP | Lower MIC GAIN; the default +30 dB may be too high in a loud room. |
| Settings keep coming back | Gain/noise/volume are stored in NVS. Change them from the UI. |

---

## Repository layout

```
M5CoreVuMix/
├── M5CoreVuMix.ino      # setup/loop, touch, buttons, serial telemetry
├── Config.h             # pins, rates, gain/noise limits
├── AudioPipeline.h/.cpp # PDM RX, ES8388, I2S1 TX, persistence, LEDs
├── VuMix.h/.cpp         # DC block, gain, pink noise, limiter, meters, scope
├── DisplayUI.h/.cpp     # landscape 320x240 UI, waveform, touch cards
├── README.md
├── LICENSE
└── .gitignore
```

---

## Acknowledgements

The I2S/ES8388 setup and the M5Canvas UI pattern were informed by the
[M5CoreNR](https://github.com/ns96/M5CoreNR) cassette-restoration project.

## License

MIT — see [LICENSE](LICENSE).

## Disclaimer

This project is a proof of concept and was written with AI assistance. Validate the
output level against your own equipment before connecting it to anything valuable.
