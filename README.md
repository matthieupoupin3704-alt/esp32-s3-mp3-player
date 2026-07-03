# ESP32-S3 MP3 Player

A pocket MP3 player built on an ESP32-S3 Super Mini, driving an SH1106 OLED,
an I2S DAC, a rotary encoder, and a DRV2605 haptic driver. Reads MP3s from a
microSD card (SD_MMC), decodes embedded cover art, and offers a menu-driven UI
with playlists, favorites, sleep timer, brightness control, and automatic
duplicate cleanup.

## Hardware

| Peripheral        | Interface | Pins (GPIO)                     |
|-------------------|-----------|---------------------------------|
| microSD           | SD_MMC    | CLK 11, CMD 12, D0 10           |
| OLED SH1106 128x64| I2C       | SDA 9, SCL 13 (400 kHz)         |
| DRV2605 haptic    | I2C       | shared with OLED                |
| I2S DAC           | I2S       | BCLK 1, LRC 2, DIN 3            |
| Rotary encoder    | GPIO      | CLK 5, DT 6, SW 44             |
| Next / Prev btns  | GPIO      | NEXT 7, PREV 8                  |
| WS2812B strip     | GPIO      | (stubbed, not yet wired)        |

The OLED is mounted in portrait (`U8G2_R1`): 64 px wide x 128 px tall.

## Board

- **ESP32-S3FH4R2** Super Mini: 4 MB flash (QD), 2 MB PSRAM.
- PlatformIO env `esp32s3_supermini`, board `esp32-s3-devkitc1-n4r2`.
- USB CDC on boot, partition scheme `huge_app.csv`.

## Features

- **Playback**: play / pause, next / prev, long-press seek (variable speed),
  volume via encoder, speaker toggle.
- **Browsing**: all tracks, per-folder playlists (folder filter), favorites.
- **Playlist logic**: shuffle (next-only, scoped to the active folder filter),
  repeat (single track).
- **Cover art**: JPEG decode + Floyd-Steinberg dithering to 1-bit, 56x56.
- **Menu**: Musiques / Lecture / Settings, with sleep timer, brightness, and
  a configurable screen-sleep timeout (persisted to NVS).
- **Auto duplicate removal**: at boot, files sharing a name are deduplicated,
  keeping the copy inside a playlist folder over one at the root (newest wins
  on a tie). A boot toast reports how many were removed.
- **Haptics**: DRV2605 clicks / ticks / bumps tied to UI actions.
- **Power UX**: auto-dim after 30 s, screen off after a configurable timeout;
  any input wakes the display.

## Building

Requires [PlatformIO](https://platformio.org/).

```sh
pio run                    # build
pio run --target upload    # flash
pio device monitor         # serial @ 115200
```

## IMPORTANT: local patch to ESP32-audioI2S

This project pins `ESP32-audioI2S` at tag `3.4.5` and applies a **local patch**
to fix an early-EOF bug on seek (tracks ended ID3-tag-size too early because a
seek set `m_audioDataReadPtr` to an absolute file position where a value
relative to `m_audioDataStart` was expected).

The patch lives in [`patches/audioI2S-seek.patch`](patches/audioI2S-seek.patch).
It edits a file **under `.pio/libdeps/`, which is gitignored**, so it does not
survive a dependency refresh. **Re-apply it after any of:**

- fresh checkout (first `pio run` that downloads deps),
- `pio pkg update`,
- a clean that wipes `.pio/libdeps`.

To apply, open
`.pio/libdeps/esp32s3_supermini/ESP32-audioI2S/src/Audio.cpp`, find the two
`m_audioDataReadPtr = ...newFilePos;` assignments (in `processLocalFile()` and
`playWebFile()`), and replace them with the relative form documented in the
patch file. A `PATCH:` comment marks a successful application.

## Project layout

```
src/
  main.cpp        boot + main input/render loop
  audio_mod.*     ESP32-audioI2S wrapper, cover art, tone/EQ
  display.*       U8g2 rendering: player screen, menu, toasts
  menu.*          menu state machine (pages, selection, actions)
  storage.*       SD_MMC playlist, folders, favorites, NVS, dedup
  player.*        playback state, volume, shuffle/repeat, sleep timer
  input.*         encoder (ISR quadrature) + button decoding
  haptic.*        DRV2605 patterns
  i2c.*           shared I2C bus init
  leds.*          WS2812B stub (FastLED, not yet active)
patches/
  audioI2S-seek.patch
```

## Roadmap

- WS2812B LED effects (stub present).
- EQ presets (audio wrapper supports `setTone`).
- OLED waveform (needs RMS extraction).
- Screen saver, M3U playlists, ReplayGain.
