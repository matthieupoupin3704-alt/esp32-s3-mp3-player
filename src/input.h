#pragma once

static constexpr int SW_NEXT = 7;  // GPIO7 (SW_PLAY = next)
static constexpr int SW_PREV = 8;  // GPIO8 (SW_BACK = prev)

static constexpr int CLK = 5;      // GPIO5 (CLK)
static constexpr int DT  = 6;      // GPIO6 (DT)
static constexpr int SW  = 44;     // GPIO44 (encoder SW)

static constexpr unsigned DEBOUNCE_DELAY_MS       = 50;
static constexpr unsigned LONG_PRESS_THRESHOLD_MS = 500;
static constexpr unsigned REPEAT_INITIAL_MS       = 150;
static constexpr unsigned REPEAT_MIN_MS           = 40;
static constexpr unsigned DOUBLE_CLICK_MS         = 220;

enum class InputEvent {
    NONE,
    BTN_NEXT,
    BTN_PREV,
    BTN_NEXT_DOUBLE,
    BTN_PREV_DOUBLE,
    BTN_NEXT_CLICK_LONG,
    BTN_PREV_CLICK_LONG,
    ENCODER_ROTATE_CW,
    ENCODER_ROTATE_CCW,
    ENCODER_CLICK_SHORT,
    ENCODER_CLICK_LONG,
    ENCODER_DOUBLE,
};

bool input_init();

InputEvent input_poll();
int input_encoder_delta();  // signed steps since last poll, magnitude > 1 when spinning fast
