#pragma once

// WS2812B ambient LEDs: placeholder.
//
// The 6 WS2812B are on the board but nothing drives them yet. Implementing
// this means re-adding `fastled/FastLED` to lib_deps in platformio.ini
// (currently commented out so it is not compiled for nothing) and including
// <FastLED.h> here -- note the capitalisation, the library header is
// FastLED.h, which matters on case-sensitive filesystems.
//
// Planned: RMS-driven brightness, hue taken from the dominant colour of the
// current cover art.
