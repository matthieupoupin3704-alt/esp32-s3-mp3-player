# ESP32-S3 MP3 Player

A pocket MP3 player built on an ESP32-S3 Super Mini, driving an SH1106 OLED,
an I2S DAC, a rotary encoder, and a DRV2605 haptic driver. Reads MP3s from a
microSD card (SD_MMC), decodes embedded cover art, and offers a menu-driven UI
with playlists, favorites, sleep timer, brightness control, and automatic
duplicate cleanup.

<p align="center"><img src="images/player-photo.jpg" alt="Player running on the assembled board" width="320"></p>

<p align="center"><video src="images/player-demo.mp4" width="320" controls muted loop></video></p>

*The v1 board powered up: OLED showing the cover art, title, artist and seek bar (photo), and a short demo clip ([MP4](images/player-demo.mp4) if the player does not load).*

![PCB 3D render](images/pcb-iso.png)

## Hardware

| Peripheral        | Interface | Pins (GPIO)                     |
|-------------------|-----------|---------------------------------|
| microSD           | SD_MMC    | CLK 11, CMD 12, D0 10           |
| OLED SH1106 128x64| I2C       | SDA 9, SCL 13 (400 kHz)         |
| DRV2605 haptic    | I2C       | shared with OLED                |
| I2S DAC           | I2S       | BCLK 1, LRC 2, DIN 3            |
| Rotary encoder    | GPIO      | CLK 5, DT 6, SW 44             |
| Next / Prev btns  | GPIO      | NEXT 7, PREV 8                  |
| WS2812B (6×)      | GPIO      | (stubbed, not yet wired)        |

The OLED is mounted in portrait (`U8G2_R1`): 64 px wide x 128 px tall.

## Board

- **ESP32-S3FH4R2** Super Mini: 4 MB flash (QD), 2 MB PSRAM.
- PlatformIO env `esp32s3_supermini`, board `esp32-s3-devkitc1-n4r2`.
- USB CDC on boot, partition scheme `huge_app.csv`.

### Renders

| Top | Bottom |
|-----|--------|
| ![Top](images/pcb-top.png) | ![Bottom](images/pcb-bottom.png) |

## Bill of materials

The v1 board is a carrier for off-the-shelf breakout modules, not an assembled
PCB: it is ordered bare, then the 2.54 mm headers are soldered and the modules
plugged in (see [Design notes](#board-1)). The links point to generic searches
so that they keep working when individual listings disappear.

| Module / part | Role | Interface | Find it |
|---------------|------|-----------|---------|
| ESP32-S3 Super Mini | Main MCU (4 MB flash, 2 MB PSRAM) | n/a | [search](https://www.aliexpress.com/wholesale?SearchText=ESP32-S3+Super+Mini) |
| MAX98357A | I2S class-D amp → speaker | I2S | [search](https://www.aliexpress.com/wholesale?SearchText=MAX98357A+module) |
| PCM5102 | I2S DAC (3.5 mm jack on-module) | I2S | [search](https://www.aliexpress.com/wholesale?SearchText=PCM5102+module) |
| SH1106 OLED 1.3" 128×64 | Display | I2C | [search](https://www.aliexpress.com/wholesale?SearchText=SH1106+1.3+OLED+I2C) |
| KY-040 | Rotary encoder (nav / volume) | GPIO | [search](https://www.aliexpress.com/wholesale?SearchText=KY-040+rotary+encoder) |
| DRV2605 | Haptic driver | I2C | [search](https://www.aliexpress.com/wholesale?SearchText=DRV2605+module) |
| micro-SD module | MP3 library storage | SPI / SD_MMC | [search](https://www.aliexpress.com/wholesale?SearchText=micro+SD+card+module+SPI) |
| TP4056 | LiPo charger + protection | n/a | [search](https://www.aliexpress.com/wholesale?SearchText=TP4056+USB-C+module) |
| MT3608 | Boost 3.7 V → 5 V | n/a | [search](https://www.aliexpress.com/wholesale?SearchText=MT3608+step+up+module) |
| LiPo 3.7 V 1000 mAh | Battery | n/a | [search](https://www.aliexpress.com/wholesale?SearchText=LiPo+3.7V+1000mAh) |
| Speaker 4 Ω 3 W (square) | Internal audio out | n/a | [search](https://www.aliexpress.com/wholesale?SearchText=speaker+4ohm+3W+square) |
| 6× WS2812B (individual) | Ambient LEDs | GPIO (330 Ω) | [search](https://www.aliexpress.com/wholesale?SearchText=WS2812B+individual+LED) |
| 2× Kailh Choc v2 | Transport buttons | GPIO | [search](https://www.aliexpress.com/wholesale?SearchText=Kailh+Choc+v2) |
| 1027 vibration motor | Haptic feedback | n/a | [search](https://www.aliexpress.com/wholesale?SearchText=1027+vibration+motor) |
| R1 330 Ω, R2 10 kΩ | WS2812B series / encoder pull | n/a | any |

Full KiCad-exported netlist BOM (carrier footprints, not the modules) is in
[`hardware/bom.csv`](hardware/bom.csv).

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

## Local patch to ESP32-audioI2S (required)

This project pins `ESP32-audioI2S` at tag `3.4.5` and applies a **local patch**
to fix an early end-of-file bug after a seek: tracks stopped early, by the size
of the ID3 tag, because a seek set `m_audioDataReadPtr` to an absolute file
position where a value relative to `m_audioDataStart` was expected.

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

## Design notes

### Board

Every functional block is a breakout module on 2.54 mm headers (ESP32-S3 Super
Mini, MAX98357A, PCM5102, TP4056, MT3608, DRV2605, SD reader, KY-040). Only the
two Kailh switches, two resistors and the test points are discrete parts. This
kept the first PCB cheap, repairable and easy to assemble by hand, at the cost
of thickness: the headers add a lot of height.

Schematic, BOM and fabrication files are in [`hardware/`](hardware/).

### Audio path

The MAX98357A (speaker amp) and PCM5102 (DAC to the 3.5 mm jack) share one I2S
bus, BCLK 1 / LRC 2 / DIN 3. Muting the speaker goes through the MAX98357A
`SD` pin rather than reconfiguring I2S.

PCM5102 `SCK` is tied to GND, which puts it in SCK-less mode: the internal PLL
recovers the clock from BCK after 16 LRCK periods, so the ESP32 never has to
produce an MCLK.

MAX98357A `GAIN` is left floating, which is a defined 9 dB, not a don't-care.

### GPIO43 drives the amplifier shutdown

Pin budget put the MAX98357A `SD` line on GPIO43, which is also UART0 TX. The
S3 writes its boot log there on every reset and the amplifier hears it as
toggling. Handled in firmware with `CORE_DEBUG_LEVEL=0` and USB CDC as the
console. On an S3, GPIO43/44 are best treated as unavailable.

### Power

The Super Mini's own LiPo charger is limited to ~300 mA, so the cell goes to an
external TP4056 (1 A, DW01A protection) and an MT3608 boost feeds 5 V back into
the board. Only one charger is wired to the cell.

The MT3608 in SOT-23 is a ~1 A continuous part in practice despite the 2 A on
the datasheet; the limit is thermal.

The TP4056 USB-C breakout charges from most USB-A and USB-C supplies but stays
dead on some high-wattage USB-C PD chargers, reading 0 V on IN+/IN- with a
multimeter. Not a module fault: it does carry its CC resistors, otherwise no
USB-C source would work at all. Chargers that implement PD strictly will not
emit legacy 5 V until a full PD handshake happens, and this module never
negotiates one. On a future board with a bare TP4056, fit the two 5.1 kΩ CC
pull-downs yourself.

### Display

The OLED is not part of the PCB footprint. It plugs into a 1x4 female header
(J14: GND, VCC, SCL, SDA) that deliberately holds it as high as possible above
the board, so the panel sits close to the top face of the future enclosure
rather than deep inside it. The cost is stack height: that header is one of
the reasons this build is thicker than it needs to be.

The player layout is designed for the portrait orientation described in
[Hardware](#hardware).

### Cover art

Album art comes out of ID3v2 `APIC` frames and has to land on a 1-bit panel:

1. parse the `APIC` frame directly off the SD card,
2. decode with JPEGDEC to RGB565, letting it choose the scale factor from the
   source resolution,
3. nearest-neighbour downscale to 56x56 greyscale,
4. stretch the histogram to 0-255, threshold on the median,
5. Floyd-Steinberg dither to 1-bit, drawn as an XBM.

A fixed threshold turns most covers into a black or white blob, so the stretch
plus median threshold is what makes both dark and bright artwork readable, and
the dithering is what conveys gradients on a panel with no grey. Heavily
saturated covers still come out poorly.

### Seek

Seeking exposed the ESP32-audioI2S bug described above. Two related traps in
the same library: `setTimeOffset()` calls `stopSong()` when the computed time
runs past the end of the track, so `setAudioPlayTime()` (which clamps) is the
right call for scrubbing.

Frame-accurate scrubbing would need a low-level decoder (libmad, helix) driven
frame by frame. What is implemented is a scrub *effect* instead: a wow/flutter
delay line plus LCG scratch noise over the seek, at three speeds.

### Storage

The card runs in SD_MMC 1-bit mode (CLK 11 / CMD 12 / D0 10) at 40 MHz rather
than over SPI: faster for the same three wires, and it leaves SPI free.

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
  leds.*          WS2812B stub (empty; FastLED commented out of lib_deps)
patches/
  audioI2S-seek.patch
hardware/
  schematic.pdf   KiCad schematic export
  bom.csv         bill of materials
  gerbers.zip     fabrication files (copper, mask, paste, silkscreen,
                  edge cuts, drill), as sent to the fab
```

## Roadmap

- WS2812B LED effects: `src/leds.*` is an empty stub and FastLED is commented
  out of `lib_deps`; both come back when the LEDs are wired.
- EQ presets (audio wrapper supports `setTone`).
- OLED waveform (needs RMS extraction).
- Screen saver, M3U playlists, ReplayGain.
- Enclosure (see [Status](#status)).

## Status

Firmware runs on the assembled board (PCB from JLCPCB, 2 layers, HASL). The
enclosure CAD is still in progress and nothing has been printed, so there are
no photos of a finished unit yet.

## License

MIT, see [LICENSE](LICENSE).
