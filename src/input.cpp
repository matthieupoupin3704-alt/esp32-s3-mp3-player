#include "input.h"
#include <Arduino.h>

// Encoder rotation accumulated in ISR, consumed in input_poll
static volatile int s_enc_delta;
static int          s_enc_state;
static int          s_last_delta;  // exposed via input_encoder_delta()

struct BtnState {
    bool     pressed;
    uint32_t press_start;
    bool     pending;          // single click waiting for double-click window
    uint32_t release_time;
    bool     ramp_active;      // long-press ramp repeat in progress
    uint32_t ramp_next_ms;     // next repeat fire time
    unsigned ramp_interval_ms; // current repeat interval
};

static BtnState s_next;
static BtnState s_prev;
static BtnState s_enc_btn;

enum class EncoderBtnState : uint8_t {
    Idle,
    FirstDown,
    WaitSecond,
    SecondDown,
    LongHeld,
};

static EncoderBtnState s_encoder_btn = EncoderBtnState::Idle;
static uint32_t s_encoder_press_time = 0;
static uint32_t s_encoder_release_time = 0;

static const int8_t transitions[16] = {
     0, -1,  1,  0,
     1,  0,  0, -1,
    -1,  0,  0,  1,
     0,  1, -1,  0
};

static void IRAM_ATTR isr_encoder() {
    int clk = digitalRead(CLK);
    int dt  = digitalRead(DT);
    int new_state = (clk << 1) | dt;
    s_enc_delta += transitions[(s_enc_state << 2) | new_state];
    s_enc_state = new_state;
}

bool input_init() {
    pinMode(SW_NEXT, INPUT_PULLUP);
    pinMode(SW_PREV, INPUT_PULLUP);
    pinMode(CLK,     INPUT_PULLUP);
    pinMode(DT,      INPUT_PULLUP);
    pinMode(SW,      INPUT_PULLUP);

    s_enc_state = (digitalRead(CLK) << 1) | digitalRead(DT);
    s_enc_delta = 0;

    attachInterrupt(digitalPinToInterrupt(CLK), isr_encoder, CHANGE);
    attachInterrupt(digitalPinToInterrupt(DT),  isr_encoder, CHANGE);
    return true;
}

// Process one button per poll. Returns event or NONE.
static InputEvent poll_btn(BtnState& s, bool down,
                           InputEvent ev_single, InputEvent ev_double,
                           InputEvent ev_long, InputEvent ev_ramp) {
    uint32_t now = millis();

    if (down && !s.pressed) {
        s.pressed      = true;
        s.press_start  = now;
        s.ramp_active  = false;

        if (s.pending && (now - s.release_time) < DOUBLE_CLICK_MS) {
            s.pending = false;
            return ev_double;
        } else {
            s.pending = true;
        }
    } else if (down && s.pressed) {
        uint32_t held = now - s.press_start;
        if (!s.ramp_active && held >= LONG_PRESS_THRESHOLD_MS) {
            s.ramp_active      = true;
            s.pending          = false;
            s.ramp_interval_ms = REPEAT_INITIAL_MS;
            s.ramp_next_ms     = now + s.ramp_interval_ms;
            return ev_long; // one-shot long press event
        }
        if (s.ramp_active && now >= s.ramp_next_ms) {
            if (s.ramp_interval_ms > REPEAT_MIN_MS)
                s.ramp_interval_ms = s.ramp_interval_ms * 70 / 100;
            s.ramp_next_ms = now + s.ramp_interval_ms;
            return ev_ramp;
        }
    } else if (!down && s.pressed) {
        s.release_time = now;
        s.pressed      = false;
        s.ramp_active  = false;
    }

    if (s.pending && !s.pressed && (now - s.release_time) >= DOUBLE_CLICK_MS) {
        s.pending = false;
        return ev_single;
    }

    return InputEvent::NONE;
}

InputEvent input_poll() {
    InputEvent event = InputEvent::NONE;
    uint32_t now = millis();

    // Consume accumulated encoder delta atomically
    portDISABLE_INTERRUPTS();
    int delta = s_enc_delta;
    s_enc_delta = 0;
    portENABLE_INTERRUPTS();

    // Convert raw quadrature delta to steps (2 pulses per detent)
    int steps = delta / 2;
    s_last_delta = steps;

    if (steps > 0)       event = InputEvent::ENCODER_ROTATE_CW;
    else if (steps < 0)  event = InputEvent::ENCODER_ROTATE_CCW;

    // Encoder button: explicit short / double / long state machine.
    bool enc_down = (digitalRead(SW) == LOW);
    switch (s_encoder_btn) {
        case EncoderBtnState::Idle:
            if (enc_down) {
                s_encoder_btn = EncoderBtnState::FirstDown;
                s_encoder_press_time = now;
            }
            break;

        case EncoderBtnState::FirstDown:
            if (enc_down) {
                if ((now - s_encoder_press_time) >= LONG_PRESS_THRESHOLD_MS) {
                    s_encoder_btn = EncoderBtnState::LongHeld;
                    event = InputEvent::ENCODER_CLICK_LONG;
                }
            } else {
                s_encoder_btn = EncoderBtnState::WaitSecond;
                s_encoder_release_time = now;
            }
            break;

        case EncoderBtnState::WaitSecond:
            if (enc_down) {
                if ((now - s_encoder_release_time) < DOUBLE_CLICK_MS) {
                    s_encoder_btn = EncoderBtnState::SecondDown;
                } else {
                    s_encoder_btn = EncoderBtnState::FirstDown;
                    s_encoder_press_time = now;
                }
            } else if ((now - s_encoder_release_time) >= DOUBLE_CLICK_MS) {
                s_encoder_btn = EncoderBtnState::Idle;
                event = InputEvent::ENCODER_CLICK_SHORT;
            }
            break;

        case EncoderBtnState::SecondDown:
            if (!enc_down) {
                s_encoder_btn = EncoderBtnState::Idle;
                event = InputEvent::ENCODER_DOUBLE;
            }
            break;

        case EncoderBtnState::LongHeld:
            if (!enc_down) {
                s_encoder_btn = EncoderBtnState::Idle;
            }
            break;
    }

    if (event == InputEvent::NONE) {
        event = poll_btn(s_next, digitalRead(SW_NEXT) == LOW,
                         InputEvent::BTN_NEXT, InputEvent::BTN_NEXT_DOUBLE,
                         InputEvent::BTN_NEXT_CLICK_LONG, InputEvent::BTN_NEXT_CLICK_LONG);
    }
    if (event == InputEvent::NONE) {
        event = poll_btn(s_prev, digitalRead(SW_PREV) == LOW,
                         InputEvent::BTN_PREV, InputEvent::BTN_PREV_DOUBLE,
                         InputEvent::BTN_PREV_CLICK_LONG, InputEvent::BTN_PREV_CLICK_LONG);
    }

    return event;
}

int input_encoder_delta() { return s_last_delta; }
