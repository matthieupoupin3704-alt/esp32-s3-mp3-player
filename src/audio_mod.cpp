#include "audio_mod.h"
#include <string>
#include <vector>
#include <SD_MMC.h>
#include "player.h"

// #define AUDIO_DEBUG   // uncomment to enable Serial debug logs

static Audio audio;
static TrackInfo s_track_info;
static std::string s_current_file;
static bool s_track_ended = false;
static std::vector<uint8_t> s_cover_data;

static float s_fade = 1.0f; //current fade factor
static float s_fade_target = 1.0f; //target fade factor
static float s_fade_from = 1.0f; //fade factor at start of fade
static uint32_t s_fade_start = 0; //millis() when fade started
static uint32_t s_fade_duration = 350; //duration of fade in millis
static std::string s_pending_path; //path to play after fade out

static bool     s_scrubbing       = false;   // tape warble active
static uint32_t s_scratch_until   = 0;       // millis() deadline for scratch noise
static float    s_scrub_vol       = 1.0f;    // volume factor during scrub
static uint32_t s_noise_phase     = 0;       // LCG state for cheap white noise

static uint32_t lcg_next(uint32_t s) { return s * 1664525u + 1013904223u; }

// Tape-style wow/flutter: modulated delay line read at a wobbling rate.
// The read head trails the write head by half the ring; its speed is
// modulated by two incommensurate LFOs (flutter + slow wow) plus a
// "tape grab" pitch dip at scrub start. Depth/speed scale with scrub speed.
static constexpr int SCRUB_RING = 2048;                // stereo frames (~46ms @44k1)
static int32_t  s_ring[SCRUB_RING * 2];
static uint32_t s_ring_w       = 0;                    // absolute write index (frames)
static float    s_ring_r       = 0.0f;                 // fractional read index
static float    s_lfo_phase    = 0.0f;                 // flutter LFO
static float    s_lfo2_phase   = 0.0f;                 // slow wow LFO
static float    s_wobble_depth = 0.045f;               // pitch bend depth (speed-scaled)
static float    s_lfo_hz       = 6.0f;                 // flutter rate (speed-scaled)
static float    s_rate_ramp    = 0.0f;                 // tape-grab dip, decays to 0
static int32_t  s_scratch_gain = 800;                  // noise level (speed-scaled)
static int32_t  s_noise_lp     = 0;                    // one-pole LPF state for noise
static bool     s_ring_primed  = false;


static std::string strip_non_ascii(const char* src) {
    std::string out;
    for (const char* p = src; *p; ++p) {
        if ((unsigned char)*p < 128) out += *p;
    }
    return out;
}

void audio_process_i2s(int32_t* outBuff, int16_t validSamples, bool* continuesI2S) {
    float t = (millis() - s_fade_start) / (float)s_fade_duration;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    s_fade = s_fade_from + (s_fade_target - s_fade_from) * t;
#ifdef AUDIO_DEBUG
    static bool printed = false;
    if (!printed) { Serial.println("audio_process_i2s called"); printed = true; }
    if (s_fade_target == 0.0f)
        Serial.printf("fade t=%.2f s_fade=%.2f\n", t, s_fade);
#endif
    if (t >= 1.0f && s_fade_target == 0.0f) {
        if (!s_pending_path.empty()) {
            audio.connecttoFS(SD_MMC, s_pending_path.c_str());
            s_pending_path.clear();
        }
        s_fade_from     = 0.0f;
        s_fade_target   = 1.0f;
        s_fade_start    = millis();
        s_fade_duration = 350;
    }
    float vol = s_fade * s_scrub_vol;

    if (s_scrubbing && validSamples > 0) {
        // Feed the delay line with the incoming frames
        for (int i = 0; i < validSamples; ++i) {
            uint32_t w = (s_ring_w + i) % SCRUB_RING;
            s_ring[w * 2]     = outBuff[i * 2];
            s_ring[w * 2 + 1] = outBuff[i * 2 + 1];
        }
        s_ring_w += validSamples;

        float target = (float)s_ring_w - SCRUB_RING * 0.5f;
        if (!s_ring_primed) {
            s_ring_r      = target;
            s_lfo_phase   = 0.0f;
            s_ring_primed = true;
        }
        // Snap back if the read head drifted out of the safe window
        if (s_ring_r > (float)s_ring_w - 2.0f ||
            s_ring_r < (float)s_ring_w - (float)SCRUB_RING + 2.0f)
            s_ring_r = target;

        // Gentle pull toward the nominal delay so wobble never drifts away
        float bias = (target - s_ring_r) * 0.002f;
        if (bias >  0.02f) bias =  0.02f;
        if (bias < -0.02f) bias = -0.02f;

        float sr = (float)audio.getSampleRate();
        if (sr < 8000.0f) sr = 44100.0f;
        float lfo_inc  = 2.0f * (float)PI * s_lfo_hz / sr;
        float lfo2_inc = 2.0f * (float)PI * 1.3f / sr;   // slow wow

        for (int i = 0; i < validSamples; ++i) {
            float rate = 1.0f + s_wobble_depth * sinf(s_lfo_phase)
                              + 0.012f * sinf(s_lfo2_phase)
                              + s_rate_ramp + bias;
            s_rate_ramp *= 0.9998f;   // tape-grab dip decays (~110ms @44k1)
            s_lfo_phase  += lfo_inc;
            s_lfo2_phase += lfo2_inc;
            if (s_lfo_phase  > 2.0f * (float)PI) s_lfo_phase  -= 2.0f * (float)PI;
            if (s_lfo2_phase > 2.0f * (float)PI) s_lfo2_phase -= 2.0f * (float)PI;

            uint32_t i0   = (uint32_t)s_ring_r;
            float    frac = s_ring_r - (float)i0;
            uint32_t a = i0 % SCRUB_RING;
            uint32_t b = (i0 + 1) % SCRUB_RING;
            float l = s_ring[a * 2]     + frac * (s_ring[b * 2]     - s_ring[a * 2]);
            float r = s_ring[a * 2 + 1] + frac * (s_ring[b * 2 + 1] - s_ring[a * 2 + 1]);
            outBuff[i * 2]     = (int32_t)(l * vol);
            outBuff[i * 2 + 1] = (int32_t)(r * vol);
            s_ring_r += rate;
        }
    } else {
        for (int i = 0; i < validSamples * 2; ++i)
            outBuff[i] = (int32_t)(outBuff[i] * vol);
    }

    // Scratch noise: low-passed white noise burst for 40ms after each seek.
    // The one-pole filter turns digital hiss into a duller "tape friction" sound.
    if (millis() < s_scratch_until) {
        for (int i = 0; i < validSamples * 2; ++i) {
            s_noise_phase = lcg_next(s_noise_phase);
            int32_t noise = (int32_t)(int16_t)(s_noise_phase >> 16);
            s_noise_lp += (noise - s_noise_lp) >> 2;
            outBuff[i] = (outBuff[i] * 3 + s_noise_lp * s_scratch_gain) / 4;
        }
    }
}

bool audio_init() {
    audio.setPinout(I2S_BCLK, I2S_LRC, I2S_DIN);
    audio.setVolume(15);
    audio.setTone(4, 0, 2);

    Audio::audio_info_callback = [](Audio::msg_t msg) {
        if (msg.e == Audio::evt_eof)     { s_track_info = {}; s_track_ended = true; }
        if (msg.e == Audio::evt_id3data) {
            String s(msg.msg);
            if (s.startsWith("Title:") && s_track_info.title.empty()) {
                s.remove(0, 6); s.trim(); s_track_info.title = strip_non_ascii(s.c_str());
            } else if (s.startsWith("Artist:") && s_track_info.artist.empty()) {
                s.remove(0, 7); s.trim(); s_track_info.artist = strip_non_ascii(s.c_str());
            } else if (s.startsWith("Album:") && s_track_info.album.empty()) {
                s.remove(0, 6); s.trim(); s_track_info.album = strip_non_ascii(s.c_str());
            }
        }
    };

    return true;
}

void audio_play(const char* path) {
    s_current_file = path;
    s_track_info   = {};
    s_track_ended  = false;
    audio_extract_cover(path);
    if (!audio.isRunning() || player_get_volume() < 3) {
        audio.connecttoFS(SD_MMC, path, 0);
    }
    else {
        s_pending_path = path;
        s_fade_target = 0.0f;
        s_fade_from   = s_fade;
        s_fade_start  = millis();
    }
}

void audio_stop() {
    audio.stopSong();
}

void audio_loop() {
    audio.loop();
}

void audio_set_volume(int volume) {
    audio.setVolume(volume);
}

void audio_pause_resume() {
    audio.pauseResume();
}

std::string audio_get_current_track() {
    return s_current_file;
}

const TrackInfo& audio_get_track_info() {
    return s_track_info;
}

bool audio_track_ended() {
    if (s_track_ended) { s_track_ended = false; return true; }
    return false;
}

uint32_t audio_get_current_time() { return audio.getAudioCurrentTime(); }
uint32_t audio_get_duration()     { return audio.getAudioFileDuration(); }
bool     audio_is_playing()       { return audio.isRunning(); }

const std::vector<uint8_t>& audio_get_cover() { return s_cover_data; }

static std::string read_id3_text(File& f, uint32_t fsize) {
    if (fsize < 2 || fsize > 512) { f.seek(f.position() + fsize); return ""; }
    uint8_t enc; f.read(&enc, 1);
    uint32_t len = fsize - 1;
    std::string out;
    out.resize(len);
    f.read((uint8_t*)out.data(), len);
    // Strip BOM and null padding
    if (enc == 1 || enc == 2) {
        // UTF-16: naive latin subset, take every other byte starting at byte 0 or 1
        int start = (out.size() >= 2 && (uint8_t)out[0] == 0xFF) ? 1 : 0;
        std::string tmp;
        for (size_t i = start; i + 1 < out.size(); i += 2)
            if (out[i + 1] == 0 && (unsigned char)out[i] < 128 && out[i] != 0)
                tmp += out[i];
        return tmp;
    }
    // Strip trailing nulls
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return strip_non_ascii(out.c_str());
}

void audio_extract_cover(const char* path) {
    s_cover_data.clear();
    s_track_info = {};
    File f = SD_MMC.open(path);
    if (!f) return;

    uint8_t hdr[10];
    if (f.read(hdr, 10) != 10) { f.close(); return; }
    if (hdr[0] != 'I' || hdr[1] != 'D' || hdr[2] != '3') { f.close(); return; }

    uint8_t ver = hdr[3];  // 2 = ID3v2.2, 3 = ID3v2.3, 4 = ID3v2.4

    uint32_t tag_size = ((uint32_t)(hdr[6] & 0x7F) << 21) |
                        ((uint32_t)(hdr[7] & 0x7F) << 14) |
                        ((uint32_t)(hdr[8] & 0x7F) << 7)  |
                         (uint32_t)(hdr[9] & 0x7F);

    // ID3v2.2: 3-char frame IDs + 3-byte sizes
    if (ver == 2) {
        uint32_t pos = 10;
        while (pos + 6 <= tag_size + 10) {
            uint8_t fh[6];
            if (f.read(fh, 6) != 6) break;
            pos += 6;
            char fid[4] = {0};
            memcpy(fid, fh, 3);
            uint32_t fsize = ((uint32_t)fh[3] << 16) | ((uint32_t)fh[4] << 8) | fh[5];
            if (fsize == 0 || fsize > 500000) { f.seek(pos + fsize); pos += fsize; continue; }
            if (strcmp(fid, "TT2") == 0) {
                s_track_info.title = read_id3_text(f, fsize);
                pos += fsize;
            } else if (strcmp(fid, "TP1") == 0) {
                s_track_info.artist = read_id3_text(f, fsize);
                pos += fsize;
            } else if (strcmp(fid, "PIC") == 0) {
                // PIC: encoding(1) + image_format(3) + pic_type(1) + description + \0 + data
                uint8_t enc; f.read(&enc, 1);
                uint8_t fmt[3]; f.read(fmt, 3);
                uint8_t pic_type; f.read(&pic_type, 1);
                uint32_t consumed = 5;
                if (enc == 1) {
                    uint8_t prev = 0xff;
                    while (consumed < fsize) {
                        uint8_t c; f.read(&c, 1); consumed++;
                        if (prev == 0 && c == 0) break;
                        prev = c;
                    }
                } else {
                    while (consumed < fsize) { uint8_t c; f.read(&c, 1); consumed++; if (c == 0) break; }
                }
                uint32_t img_size = fsize - consumed;
                if (img_size > 0 && img_size < 200000) {
                    s_cover_data.resize(img_size);
                    f.read(s_cover_data.data(), img_size);
                }
                pos += fsize;
            } else {
                f.seek(pos + fsize);
                pos += fsize;
            }
        }
        f.close();
        return;
    }

    // ID3v2.3 and ID3v2.4: 4-char frame IDs + 4-byte sizes
    uint32_t pos = 10;
    while (pos + 10 <= tag_size) {
        uint8_t frame_hdr[10];
        if (f.read(frame_hdr, 10) != 10) break;
        pos += 10;

        char fid[5] = {0};
        memcpy(fid, frame_hdr, 4);

        uint32_t fsize;
        if (ver >= 4) {
            // ID3v2.4: frame size is synchsafe
            fsize = ((uint32_t)(frame_hdr[4] & 0x7F) << 21) |
                    ((uint32_t)(frame_hdr[5] & 0x7F) << 14) |
                    ((uint32_t)(frame_hdr[6] & 0x7F) << 7)  |
                     (uint32_t)(frame_hdr[7] & 0x7F);
        } else {
            // ID3v2.3: frame size is plain 32-bit big-endian
            fsize = ((uint32_t)frame_hdr[4] << 24) | ((uint32_t)frame_hdr[5] << 16) |
                    ((uint32_t)frame_hdr[6] << 8)  |  (uint32_t)frame_hdr[7];
        }

        if (fsize == 0 || fsize > 500000) { f.seek(pos + fsize); pos += fsize; continue; }

        if (strcmp(fid, "TIT2") == 0) {
            s_track_info.title = read_id3_text(f, fsize);
            pos += fsize;
        } else if (strcmp(fid, "TPE1") == 0) {
            s_track_info.artist = read_id3_text(f, fsize);
            pos += fsize;
        } else if (strcmp(fid, "APIC") == 0) {
            // APIC: encoding(1) + mime(\0) + pic_type(1) + description(\0) + data
            uint8_t enc; f.read(&enc, 1);
            uint32_t consumed = 1;
            while (consumed < fsize) { uint8_t c; f.read(&c, 1); consumed++; if (c == 0) break; }
            uint8_t pic_type; f.read(&pic_type, 1); consumed++;
            if (enc == 1 || enc == 2) {
                uint8_t prev = 0xff;
                while (consumed + 1 < fsize) {
                    uint8_t c; f.read(&c, 1); consumed++;
                    if (prev == 0 && c == 0) break;
                    prev = c;
                }
            } else {
                while (consumed < fsize) { uint8_t c; f.read(&c, 1); consumed++; if (c == 0) break; }
            }
            uint32_t img_size = fsize - consumed;
            if (img_size > 0 && img_size < 200000) {
                s_cover_data.resize(img_size);
                f.read(s_cover_data.data(), img_size);
            }
            pos += fsize;
        } else {
            f.seek(pos + fsize);
            pos += fsize;
        }
    }
    f.close();
}

// Absolute scrub position in seconds, -1 = not scrubbing.
// setAudioPlayTime() seeks to an absolute time and clamps at the duration,
// unlike setTimeOffset() which calls stopSong() past the end (early-cut bug).
static int s_scrub_pos = -1;

void audio_seek(int seconds) {
    uint32_t dur = audio.getAudioFileDuration();
    if (dur < 5) return;
    if (s_scrub_pos < 0) s_scrub_pos = (int)audio.getAudioCurrentTime();
    s_scrub_pos += seconds;
    if (s_scrub_pos < 0) s_scrub_pos = 0;
    if (s_scrub_pos > (int)dur - 3) s_scrub_pos = (int)dur - 3;
    s_scratch_until = millis() + 40;
    audio.setAudioPlayTime((uint16_t)s_scrub_pos);
}

void audio_seek_reset_estimate() {
    s_scrub_pos = -1;
}

void audio_set_scrub(bool active, int speed) {
    if (active && !s_scrubbing) {
        // Fresh scrub session: clear the delay line and rebase the write index
        // (kept >= SCRUB_RING so the read head, half a ring behind, stays positive)
        memset(s_ring, 0, sizeof(s_ring));
        s_ring_w      = (s_ring_w % SCRUB_RING) + SCRUB_RING;
        s_ring_primed = false;
        s_rate_ramp   = -0.22f;   // tape grab: pitch dips then spins back up
    }
    s_scrubbing = active;
    if (active) {
        // The harder you scrub, the quieter, wobblier and noisier it gets
        s_scrub_vol    = speed >= 8 ? 0.6f : speed >= 3 ? 0.75f : 0.9f;
        s_wobble_depth = 0.030f + 0.005f * speed;   // 0.035 / 0.045 / 0.07
        s_lfo_hz       = 5.0f + 0.5f * speed;       // 5.5 / 6.5 / 9.0 Hz
        s_scratch_gain = 500 + 80 * speed;          // 580 / 740 / 1140
        audio.setTone(3, 0, -14);                   // tape muffle: soften treble
    } else {
        s_scrub_vol = 1.0f;
        audio.setTone(4, 0, 2);
    }
}
