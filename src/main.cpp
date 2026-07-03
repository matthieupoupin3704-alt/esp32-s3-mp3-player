#include <Arduino.h>
#include "i2c.h"
#include "storage.h"
#include "audio_mod.h"
#include "display.h"
#include "input.h"
#include "haptic.h"
#include "player.h"
#include "menu.h"

void setup() {
    Serial.begin(115200);
    Serial.println(F("ESP32-S3 MP3 player: starting up"));

    i2c_init();
    storage_init();
    storage_load_playlist("/");
    int duplicates_removed = storage_remove_duplicates();
    storage_load_favorites();

    audio_init();
    display_init();
    input_init();
    haptic_init();

    player_init();
    menu_init();

    if (duplicates_removed > 0) {
        char buf[20];
        snprintf(buf, sizeof(buf), "%d supprime%s", duplicates_removed, duplicates_removed > 1 ? "s" : "");
        display_toast_boot("Doublons", buf);
    }
}

void loop() {
    audio_loop();
    player_loop();

    InputEvent ev = input_poll();
    int delta = input_encoder_delta();

    if (ev != InputEvent::NONE || delta != 0) {
        if (display_is_asleep()) {
            display_notify_activity();
            return;
        }
        display_notify_activity();
    }
    if (menu_is_open()) {
        int steps = abs(delta);
        while (steps-- > 0) {
            if (delta > 0) {
                menu_next();
                haptic_tick();
            } else if (delta < 0) {
                menu_prev();
                haptic_tick();
            }
        }

        switch (ev) {
            case InputEvent::ENCODER_CLICK_SHORT:
            case InputEvent::BTN_NEXT:
                menu_select();
                break;
            case InputEvent::ENCODER_CLICK_LONG:
            case InputEvent::BTN_PREV:
                menu_back();
                break;
            default:
                break;
        }

        menu_draw();
        return;
    }

    static uint32_t s_seek_start_next = 0;
    static uint32_t s_seek_start_prev = 0;
    static int s_last_seek_delta = 0;
    bool was_seeking = s_seek_start_next != 0 || s_seek_start_prev != 0;
    if (ev != InputEvent::BTN_NEXT_CLICK_LONG) s_seek_start_next = 0;
    if (ev != InputEvent::BTN_PREV_CLICK_LONG) s_seek_start_prev = 0;
    bool is_seeking = s_seek_start_next != 0 || s_seek_start_prev != 0;
    if (was_seeking && !is_seeking) {
        audio_set_scrub(false);
        audio_seek_reset_estimate();
        s_last_seek_delta = 0;
    }

    static std::string s_fav_track;
    static bool s_is_fav = false;

    switch (ev) {
        case InputEvent::ENCODER_ROTATE_CW: {
            int steps = abs(delta);
            if (steps < 1) steps = 1;
            player_volume_up(steps);
            break;
        }
        case InputEvent::ENCODER_ROTATE_CCW: {
            int steps = abs(delta);
            if (steps < 1) steps = 1;
            player_volume_down(steps);
            break;
        }
        case InputEvent::ENCODER_CLICK_SHORT:
            player_toggle_pause();
            break;
        case InputEvent::ENCODER_DOUBLE:
            player_toggle_speaker();
            break;
        case InputEvent::BTN_NEXT_CLICK_LONG: {
            if (s_seek_start_next == 0) s_seek_start_next = millis();
            uint32_t held = millis() - s_seek_start_next;
            int current_delta = held < 1000 ? 1 : held < 3000 ? 3 : 8;
            audio_set_scrub(true, current_delta);
            if (current_delta != s_last_seek_delta) haptic_bump(); else haptic_tick();
            s_last_seek_delta = current_delta;
            player_seek(current_delta);
            break;
        }
        case InputEvent::BTN_PREV_CLICK_LONG: {
            if (s_seek_start_prev == 0) s_seek_start_prev = millis();
            uint32_t held = millis() - s_seek_start_prev;
            int current_delta = held < 1000 ? 1 : held < 3000 ? 3 : 8;
            audio_set_scrub(true, current_delta);
            if (current_delta != s_last_seek_delta) haptic_bump(); else haptic_tick();
            s_last_seek_delta = current_delta;
            player_seek(-current_delta);
            break;
        }
        case InputEvent::BTN_NEXT:
            player_play_next();
            haptic_click();
            break;
        case InputEvent::BTN_PREV:
            player_play_prev();
            haptic_click();
            break;
        case InputEvent::BTN_NEXT_DOUBLE:
            menu_favorite();
            break;
        case InputEvent::ENCODER_CLICK_LONG:
            menu_open();
            break;
        default:
            break;
    }

    uint32_t vol_changed_at = 0;
    player_volume_changed_at(vol_changed_at);

    display_update(audio_get_track_info(), player_get_volume(), vol_changed_at,
                   player_is_shuffling(), player_is_repeating(), !audio_is_playing(), s_is_fav);

    {
        std::string cur_track = audio_get_current_track();
        if (cur_track != s_fav_track || ev != InputEvent::NONE) {
            s_fav_track = cur_track;
            s_is_fav = storage_is_favorite(cur_track.c_str());
        }
    }
}