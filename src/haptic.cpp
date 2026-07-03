#include "haptic.h"
#include <Adafruit_DRV2605.h>

static Adafruit_DRV2605 drv;

static void play(uint8_t e0, uint8_t e1 = 0) {
    drv.setWaveform(0, e0);
    drv.setWaveform(1, e1);
    drv.setWaveform(2, 0);
    drv.go();
}

bool haptic_init() {
    if (!drv.begin()) {
        Serial.println("Failed to initialize DRV2605");
        return false;
    }
    drv.selectLibrary(1);
    drv.setMode(DRV2605_MODE_INTTRIG);
    return true;
}

void haptic_tick()         { play(47); }
void haptic_click()        { play(1);  }
void haptic_bump()         { play(52); }
void haptic_double_pulse() { play(47, 47); }
void haptic_limit()        { play(7);  }
