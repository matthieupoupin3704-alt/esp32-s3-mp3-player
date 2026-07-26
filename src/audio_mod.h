#pragma once

#include <Audio.h>
#include <vector>
#include <cstdint>

static constexpr int I2S_DIN  = 3;
static constexpr int I2S_BCLK = 1;
static constexpr int I2S_LRC  = 2;

struct TrackInfo {
    std::string title;
    std::string artist;
    std::string album;
};

bool audio_init();
void audio_play(const char* path);
void audio_stop();
void audio_loop();
void audio_set_volume(int volume);
void audio_pause_resume();
bool audio_track_ended();
std::string audio_get_current_track();
const TrackInfo& audio_get_track_info();
uint32_t audio_get_current_time();
bool     audio_is_playing();
uint32_t audio_get_duration();
const std::vector<uint8_t>& audio_get_cover();
void audio_extract_cover(const char* path);
// Weak hook called by ESP32-audioI2S on every I2S buffer, after volume and
// equalizer. Signature must match Audio.h exactly. Used here for crossfade
// and the scrub effect.
void audio_process_i2s(int32_t* outBuff, int16_t validSamples, bool* continuesI2S);
void audio_seek(int seconds);
void audio_seek_reset_estimate();
// speed = current seek delta (1/3/8): scales wobble, noise and volume dip
void audio_set_scrub(bool active, int speed = 1);

