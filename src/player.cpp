#include "player.h"
#include "storage.h"
#include "audio_mod.h"
#include "display.h"
#include "haptic.h"
#include <Arduino.h>

static constexpr int MAX98357_SD = 43;
static int      s_volume           = 15;
static bool     s_speaker_on       = true;
static bool     s_shuffle          = false;
static bool     s_repeat           = false;
static uint32_t s_volume_changed_at = 0;

static void speaker_set(bool on) {
    s_speaker_on = on;
    pinMode(MAX98357_SD, OUTPUT);
    digitalWrite(MAX98357_SD, on ? HIGH : LOW);
}

static void play(const char* path) {
    audio_play(path);
}

static uint32_t s_sleep_deadline = 0;
static uint32_t s_volume_save_due = 0;  // deferred NVS write, 2s after last change

void player_init() {
    speaker_set(true);

    s_volume = storage_restore_volume(15);
    audio_set_volume(s_volume);

    std::string last_path;
    if (storage_restore_last_song(last_path)) {
        play(last_path.c_str());
    } else {
        play(storage_random());
    }
}

void player_loop() {
    if (audio_track_ended()) {
        player_play_next();
        haptic_double_pulse();
    }

    if (s_sleep_deadline && millis() >= s_sleep_deadline) {
        s_sleep_deadline = 0;
        if (audio_is_playing()) audio_pause_resume();
        haptic_double_pulse();
    }

    static uint32_t s_last_save = 0;
    if (millis() - s_last_save >= 10000) {
        s_last_save = millis();
        storage_save_last_song(audio_get_current_track());
    }

    if (s_volume_save_due && millis() >= s_volume_save_due) {
        s_volume_save_due = 0;
        storage_save_volume(s_volume);
    }
}

void player_set_sleep_minutes(int minutes) {
    s_sleep_deadline = (minutes > 0) ? millis() + (uint32_t)minutes * 60000UL : 0;
}

int player_get_sleep_remaining_seconds() {
    if (!s_sleep_deadline) return -1;
    uint32_t now = millis();
    if (now >= s_sleep_deadline) return 0;
    return (int)((s_sleep_deadline - now) / 1000);
}

void player_play_next() {
    if (s_repeat)       play(storage_current_path());
    else if (s_shuffle) play(storage_random());
    else                play(storage_next());
}

void player_play_prev() {
    play(storage_prev());
}

void player_volume_up(int steps) {
    int prev = s_volume;
    s_volume = min(s_volume + steps, 18);
    audio_set_volume(s_volume);
    s_volume_changed_at = millis();
    s_volume_save_due = s_volume_changed_at + 2000;
    haptic_tick();
    if (s_volume == 18 && prev < 18) haptic_limit();
}

void player_volume_down(int steps) {
    int prev = s_volume;
    s_volume = max(s_volume - steps, 0);
    audio_set_volume(s_volume);
    s_volume_changed_at = millis();
    s_volume_save_due = s_volume_changed_at + 2000;
    haptic_tick();
    if (s_volume == 0 && prev > 0) haptic_limit();
}

void player_toggle_pause() {
    audio_pause_resume();
    haptic_click();
}

void player_toggle_speaker() {
    haptic_bump();
    speaker_set(!s_speaker_on);
    display_notify_speaker(s_speaker_on);
}

void player_toggle_shuffle() {
    s_shuffle = !s_shuffle;
    haptic_double_pulse();
}

void player_toggle_repeat() {
    s_repeat = !s_repeat;
    haptic_double_pulse();
}

int  player_get_volume()      { return s_volume; }
bool player_is_shuffling()    { return s_shuffle; }
bool player_is_repeating()    { return s_repeat; }

bool player_volume_changed_at(uint32_t& out_ts) {
    out_ts = s_volume_changed_at;
    return s_volume_changed_at > 0;
}

void player_seek(int seconds) {
    audio_seek(seconds);
}