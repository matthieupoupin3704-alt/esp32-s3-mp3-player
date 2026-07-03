#include "display.h"
#include <JPEGDEC.h>
#include "storage.h"
#include "player.h"

// SH1106 128x64, U8G2_R1: portrait 64px wide x 128px tall
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R1, U8X8_PIN_NONE);

static constexpr int      W                = 64;
static constexpr int      H                = 128;
static constexpr uint32_t VOLUME_SHOW_MS   = 2000;
static constexpr uint32_t SCROLL_STEP_MS   = 120;
static constexpr uint32_t SCROLL_PAUSE_MS  = 4000;
static constexpr uint32_t DIM_AFTER_MS     = 30000;  // dim after 30s inactivity
static uint32_t           s_off_after_ms   = 120000; // off timeout, configurable
static constexpr uint8_t  CONTRAST_FULL    = 255;
static constexpr uint8_t  CONTRAST_DIM_FLOOR = 20;

static uint32_t s_last_activity_ms = 0;
static uint8_t  s_current_contrast = CONTRAST_FULL;  // user-chosen level
static uint8_t  s_applied_contrast  = CONTRAST_FULL; // what's currently on screen (may be dimmed)
static bool        s_speaker_on = true;
static uint32_t    s_speaker_until_ms = 0;
static constexpr int      COVER_SIZE       = 56;
static constexpr int      COVER_X          = (W - COVER_SIZE) / 2;  // 4
static constexpr int      COVER_Y          = 2;

// Scrolling state
static std::string s_last_title;
static int         s_scroll_offset  = 0;
static uint32_t    s_scroll_next_ms = 0;
static bool        s_scroll_paused  = false;

// Cover decode target (1-bit dithered, 56x56)
static uint8_t  s_cover_buf[COVER_SIZE * COVER_SIZE / 8];
static bool     s_cover_ready = false;
// Intermediate grayscale buffer for two-pass decode + full Floyd-Steinberg
static uint8_t  s_gray_buf[COVER_SIZE * COVER_SIZE];

// Decoded JPEG dimensions (after scale factor applied)
static int s_jpeg_w = 0;
static int s_jpeg_h = 0;
// Temp buffer for decoded pixels before resize (max 256x256 after scaling)
#define DECODE_MAX 256
static uint8_t s_decode_buf[DECODE_MAX * DECODE_MAX];

bool display_init() {
    u8g2.begin();
    uint8_t saved = storage_restore_brightness();
    s_current_contrast = saved;
    s_applied_contrast = saved;
    u8g2.setContrast(saved);
    u8g2.clearBuffer();
    u8g2.sendBuffer();
    s_last_activity_ms = millis();
    return true;
}

static bool     s_display_asleep = false;

bool display_is_asleep() { return s_display_asleep; }
static uint32_t s_next_render_ms = 0;

// Gate shared by all render paths: powers the panel off after OFF_AFTER_MS
// idle and throttles redraws to ~30fps so the main loop stays responsive.
static bool render_gate() {
    uint32_t now = millis();
    if (s_off_after_ms > 0 && now - s_last_activity_ms >= s_off_after_ms) {
        if (!s_display_asleep) { s_display_asleep = true; u8g2.setPowerSave(1); }
        return false;
    }
    if (now < s_next_render_ms) return false;
    s_next_render_ms = now + 33;
    return true;
}

void display_notify_activity() {
    s_last_activity_ms = millis();
    if (s_display_asleep) {
        s_display_asleep = false;
        s_next_render_ms = 0;  // force redraw on next render_gate pass
        u8g2.setPowerSave(0);
    }
    if (s_applied_contrast != s_current_contrast) {
        s_applied_contrast = s_current_contrast;
        u8g2.setContrast(s_current_contrast);
    }
}

void display_set_off_timeout(uint32_t ms) { s_off_after_ms = ms; }

void display_set_brightness(uint8_t contrast) {
    s_current_contrast  = contrast;
    s_applied_contrast  = contrast;
    u8g2.setContrast(contrast);
    s_last_activity_ms = millis();
}

void display_toast_boot(const char* line1, const char* line2) {
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tf);
    if (line1) {
        int w = (int)strlen(line1) * 6;
        u8g2.drawStr((W - w) / 2, 58, line1);
    }
    u8g2.setFont(u8g2_font_5x7_tf);
    if (line2) {
        int w = (int)strlen(line2) * 5;
        u8g2.drawStr((W - w) / 2, 72, line2);
    }
    u8g2.sendBuffer();
    delay(3000);
}

void display_notify_speaker(bool on) {
    s_speaker_on = on;
    s_speaker_until_ms = millis() + 1300;
    display_notify_activity();
}

static JPEGDEC s_jpeg;

// Pass 1: write decoded pixels into s_decode_buf, stride always DECODE_MAX
// pDraw->iWidth is the internal buffer stride; iWidthUsed is the valid pixel count.
static int jpeg_draw_gray(JPEGDRAW* pDraw) {
    int stride = pDraw->iWidth;                 // stride to index pPixels
    int valid  = pDraw->iWidthUsed;             // number of valid columns
    if (valid <= 0 || valid > stride) valid = stride;
    for (int row = 0; row < pDraw->iHeight; row++) {
        int y = pDraw->y + row;
        if (y >= DECODE_MAX) break;
        for (int col = 0; col < valid; col++) {
            int x = pDraw->x + col;
            if (x >= DECODE_MAX) break;
            uint16_t raw = pDraw->pPixels[row * stride + col];
            // RGB565_BIG_ENDIAN: swap bytes to get correct RGB order on little-endian ESP32
            uint16_t px = (raw >> 8) | (raw << 8);
            int r = ((px >> 11) & 0x1F) << 3;
            int g = ((px >> 5)  & 0x3F) << 2;
            int b =  (px        & 0x1F) << 3;
            s_decode_buf[y * DECODE_MAX + x] = (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
        }
    }
    return 1;
}

static void apply_dither() {
    // 1. 3-tap separable gaussian blur (1 2 1)/4, light smoothing to preserve sharp edges
    static uint8_t blurred[COVER_SIZE * COVER_SIZE];
    static int32_t tmp[COVER_SIZE * COVER_SIZE];
    for (int y = 0; y < COVER_SIZE; y++) {
        for (int x = 0; x < COVER_SIZE; x++) {
            int v = (int)s_gray_buf[y*COVER_SIZE+x] * 2;
            if (x > 0)            v += (int)s_gray_buf[y*COVER_SIZE+x-1];
            if (x < COVER_SIZE-1) v += (int)s_gray_buf[y*COVER_SIZE+x+1];
            tmp[y*COVER_SIZE+x] = v / 4;
        }
    }
    for (int y = 0; y < COVER_SIZE; y++) {
        for (int x = 0; x < COVER_SIZE; x++) {
            int v = tmp[y*COVER_SIZE+x] * 2;
            if (y > 0)            v += tmp[(y-1)*COVER_SIZE+x];
            if (y < COVER_SIZE-1) v += tmp[(y+1)*COVER_SIZE+x];
            blurred[y*COVER_SIZE+x] = (uint8_t)(v / 4);
        }
    }

    // 2. Histogram stretch: use 2nd/98th percentile to avoid outliers crushing range,
    //    then map to [20, 235] to preserve midtones at both extremes.
    uint16_t hist_pre[256] = {};
    for (int i = 0; i < COVER_SIZE * COVER_SIZE; i++) hist_pre[blurred[i]]++;
    int total = COVER_SIZE * COVER_SIZE;
    int p2  = total * 2  / 100;
    int p98 = total * 98 / 100;
    int cumul_pre = 0;
    uint8_t lo = 0, hi = 255;
    for (int v = 0; v < 256; v++) { cumul_pre += hist_pre[v]; if (cumul_pre >= p2)  { lo = (uint8_t)v; break; } }
    cumul_pre = 0;
    for (int v = 255; v >= 0; v--) { cumul_pre += hist_pre[v]; if (cumul_pre >= (total - p98)) { hi = (uint8_t)v; break; } }
    int range = hi - lo;

    static uint8_t stretched[COVER_SIZE * COVER_SIZE];
    for (int i = 0; i < COVER_SIZE * COVER_SIZE; i++) {
        int v = (range > 8) ? (blurred[i] - lo) * 180 / range + 20 : blurred[i];
        stretched[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }

    // 3. Otsu threshold
    uint16_t hist[256] = {};
    for (int i = 0; i < COVER_SIZE * COVER_SIZE; i++) hist[stretched[i]]++;
    int sum_all = 0;
    for (int i = 0; i < 256; i++) sum_all += i * hist[i];
    int sum_b = 0, w_b = 0, best_t = 128;
    float best_var = 0.0f;
    for (int t = 0; t < 256; t++) {
        w_b += hist[t];
        if (w_b == 0) continue;
        int w_f = total - w_b;
        if (w_f == 0) break;
        sum_b += t * hist[t];
        float mb = (float)sum_b / w_b;
        float mf = (float)(sum_all - sum_b) / w_f;
        float var = (float)w_b * w_f * (mb - mf) * (mb - mf);
        if (var > best_var) { best_var = var; best_t = t; }
    }

    static uint8_t thresh_map[COVER_SIZE * COVER_SIZE];
    for (int i = 0; i < COVER_SIZE * COVER_SIZE; i++) thresh_map[i] = (uint8_t)best_t;

    static int16_t err_buf[COVER_SIZE * COVER_SIZE];
    for (int i = 0; i < COVER_SIZE * COVER_SIZE; i++) err_buf[i] = (int16_t)stretched[i];
    memset(s_cover_buf, 0, sizeof(s_cover_buf));

    for (int y = 0; y < COVER_SIZE; y++) {
        for (int x = 0; x < COVER_SIZE; x++) {
            int idx = y * COVER_SIZE + x;
            int val = err_buf[idx];
            val = val < 0 ? 0 : (val > 255 ? 255 : val);
            int bit = (val >= (int)thresh_map[idx]) ? 1 : 0;
            int err = (val - (bit ? 255 : 0)) * 3 / 8;

            if (bit) s_cover_buf[idx / 8] |= (0x01 << (idx % 8));  // XBM is LSB-first

            if (x + 1 < COVER_SIZE)     err_buf[idx + 1]             += (int16_t)((err * 7) >> 4);
            if (y + 1 < COVER_SIZE) {
                if (x > 0)              err_buf[idx + COVER_SIZE - 1] += (int16_t)((err * 3) >> 4);
                                        err_buf[idx + COVER_SIZE]     += (int16_t)((err * 5) >> 4);
                if (x + 1 < COVER_SIZE) err_buf[idx + COVER_SIZE + 1] += (int16_t)((err * 1) >> 4);
            }
        }
    }
}

static void decode_cover(const std::vector<uint8_t>& data) {
    s_cover_ready = false;
    if (data.empty()) return;
    memset(s_decode_buf, 128, sizeof(s_decode_buf));

    if (!s_jpeg.openRAM((uint8_t*)data.data(), data.size(), jpeg_draw_gray))
        return;

    s_jpeg_w = s_jpeg.getWidth();
    s_jpeg_h = s_jpeg.getHeight();
    if (s_jpeg_w == 0 || s_jpeg_h == 0) { s_jpeg.close(); return; }

    // Decode at largest scale that stays >= COVER_SIZE (minimise upscaling)
    int scale = 0;
    if (s_jpeg_w >= COVER_SIZE * 8 && s_jpeg_h >= COVER_SIZE * 8) {
        scale = JPEG_SCALE_EIGHTH;
        s_jpeg_w /= 8; s_jpeg_h /= 8;
    } else if (s_jpeg_w >= COVER_SIZE * 4 && s_jpeg_h >= COVER_SIZE * 4) {
        scale = JPEG_SCALE_QUARTER;
        s_jpeg_w /= 4; s_jpeg_h /= 4;
    } else if (s_jpeg_w >= COVER_SIZE * 2 && s_jpeg_h >= COVER_SIZE * 2) {
        scale = JPEG_SCALE_HALF;
        s_jpeg_w /= 2; s_jpeg_h /= 2;
    }

    s_jpeg.setPixelType(RGB565_BIG_ENDIAN);
    s_jpeg.decode(0, 0, scale);
    s_jpeg.close();

    // Area-average resize from s_decode_buf (s_jpeg_w x s_jpeg_h) to COVER_SIZE x COVER_SIZE
    int sw = s_jpeg_w, sh = s_jpeg_h;
    for (int dy = 0; dy < COVER_SIZE; dy++) {
        int y0 = dy * sh / COVER_SIZE;
        int y1 = (dy + 1) * sh / COVER_SIZE;
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > sh)  y1 = sh;
        for (int dx = 0; dx < COVER_SIZE; dx++) {
            int x0 = dx * sw / COVER_SIZE;
            int x1 = (dx + 1) * sw / COVER_SIZE;
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > sw)  x1 = sw;
            uint32_t sum = 0, cnt = 0;
            for (int sy = y0; sy < y1; sy++)
                for (int sx = x0; sx < x1; sx++) {
                    sum += s_decode_buf[sy * DECODE_MAX + sx];
                    cnt++;
                }
            s_gray_buf[dy * COVER_SIZE + dx] = cnt ? (uint8_t)(sum / cnt) : 128;
        }
    }

    apply_dither();
    s_cover_ready = true;
}

static void draw_cover_placeholder() {
    int cx = COVER_X, cy = COVER_Y;
    u8g2.drawRFrame(cx, cy, COVER_SIZE, COVER_SIZE, 5);
    // Note drawn relative to center of the 56x56 box
    // Note occupies roughly -10..+10 horizontally, -14..+14 vertically
    int ox = cx + 28; // center x of box
    int oy = cy + 28; // center y of box
    // Head: oval, centered at (ox-2, oy+7)
    u8g2.drawEllipse(ox - 2, oy + 7, 7, 5, U8G2_DRAW_ALL);
    // Stem: from top of head up, two pixels wide
    u8g2.drawVLine(ox + 4, oy - 14, 22);
    u8g2.drawVLine(ox + 5, oy - 14, 22);
    // Flag
    u8g2.drawLine(ox + 5, oy - 14, ox + 13, oy - 8);
    u8g2.drawLine(ox + 5, oy - 11, ox + 12, oy - 6);
}

static void draw_cover() {
    if (!s_cover_ready) { draw_cover_placeholder(); return; }
    // Draw bitmap then mask corners with black pixels (radius 4)
    u8g2.drawXBM(COVER_X, COVER_Y, COVER_SIZE, COVER_SIZE, s_cover_buf);
    static constexpr int R = 4;
    // Corner masks: clear pixels outside the rounded rectangle
    // top-left
    for (int dy = 0; dy < R; dy++)
        for (int dx = 0; dx < R - dy; dx++)
            if (dx * dx + dy * dy > R * R) {
                u8g2.setDrawColor(0);
                u8g2.drawPixel(COVER_X + dx, COVER_Y + dy);
                u8g2.drawPixel(COVER_X + COVER_SIZE - 1 - dx, COVER_Y + dy);
                u8g2.drawPixel(COVER_X + dx, COVER_Y + COVER_SIZE - 1 - dy);
                u8g2.drawPixel(COVER_X + COVER_SIZE - 1 - dx, COVER_Y + COVER_SIZE - 1 - dy);
                u8g2.setDrawColor(1);
            }
    u8g2.drawRFrame(COVER_X - 1, COVER_Y - 1, COVER_SIZE + 2, COVER_SIZE + 2, R + 1);
}

static void draw_time_str(int x, int y, uint32_t sec) {
    char buf[6];
    snprintf(buf, sizeof(buf), "%02lu:%02lu", sec / 60, sec % 60);
    u8g2.drawStr(x, y, buf);
}

// Draw an open_iconic 8x8 glyph, centered in a 14px tall row.
// x = left edge, y = top of row. Baseline = y+11 for 1x iconic fonts.
static void draw_iconic(int x, int y, const uint8_t* font, uint16_t glyph) {
    u8g2.setFont(font);
    u8g2.drawGlyph(x, y + 11, glyph);
}

// Draw a menu icon: large (2x, 16px) for card layout, small (1x, 8px) for list
static void draw_menu_icon(MenuIcon icon, int x, int y, bool large = false) {
    const uint8_t* font = large ? u8g2_font_open_iconic_all_2x_t : u8g2_font_open_iconic_all_1x_t;
    int baseline_off = large ? 16 : 11;
    switch (icon) {
        case MenuIcon::Music:
        case MenuIcon::Navigation:
            u8g2.setFont(font); u8g2.drawGlyph(x, y + baseline_off, 225); break;
        case MenuIcon::Lecture:
            u8g2.setFont(font); u8g2.drawGlyph(x, y + baseline_off, 211); break;
        case MenuIcon::Settings:
            u8g2.setFont(font); u8g2.drawGlyph(x, y + baseline_off, 129); break;
        case MenuIcon::Folder:
            u8g2.setFont(font); u8g2.drawGlyph(x, y + baseline_off, 171); break;
        case MenuIcon::Clock:
            u8g2.setFont(font); u8g2.drawGlyph(x, y + baseline_off, 123); break;
        case MenuIcon::Brightness:
            u8g2.setFont(font); u8g2.drawGlyph(x, y + baseline_off, 259); break;
        case MenuIcon::Favorite:
            u8g2.setFont(font); u8g2.drawGlyph(x, y + baseline_off, 258); break;
        case MenuIcon::Shuffle:
            u8g2.setFont(font); u8g2.drawGlyph(x, y + baseline_off, 242); break;
        case MenuIcon::Repeat:
            u8g2.setFont(font); u8g2.drawGlyph(x, y + baseline_off, 204); break;
        case MenuIcon::Duplicate:
            u8g2.setFont(font); u8g2.drawGlyph(x, y + baseline_off, 138); break;
        case MenuIcon::Moon:
            u8g2.setFont(font); u8g2.drawGlyph(x, y + baseline_off, 223); break;
        case MenuIcon::None:
        default:
            break;
    }
}

// SD card: rectangle with top-left corner cut, two contacts at bottom
static const uint8_t icon_sdcard_8x8[] = {
    0xFE, // .#######
    0xFE, // .#######
    0xFF, // ########
    0xFF, // ########
    0xFF, // ########
    0xFF, // ########
    0x66, // .##..##.
    0x66, // .##..##.
};
static void draw_icon_sdcard(int x, int y) {
    u8g2.drawXBM(x, y, 8, 8, icon_sdcard_8x8);
}

static void draw_icon_play(int x, int y) {
    draw_iconic(x, y, u8g2_font_open_iconic_all_1x_t, 211); // media-play
}
static void draw_icon_pause(int x, int y) {
    draw_iconic(x, y, u8g2_font_open_iconic_all_1x_t, 210); // media-pause
}
static void draw_icon_shuffle(int x, int y) {
    draw_iconic(x, y, u8g2_font_open_iconic_all_1x_t, 242); // random
}
static void draw_icon_repeat(int x, int y) {
    draw_iconic(x, y, u8g2_font_open_iconic_all_1x_t, 204); // loop
}
static void draw_icon_star(int x, int y) {
    draw_iconic(x, y, u8g2_font_open_iconic_all_1x_t, 258); // star
}

void display_update(const TrackInfo& info, int volume, uint32_t volume_changed_at, bool shuffle, bool repeat, bool paused, bool is_favorite) {
    uint32_t now = millis();
    if (!render_gate()) return;

    // Decode cover when track changes
    static std::string s_last_cover_track;
    std::string cur_track = audio_get_current_track();
    if (cur_track != s_last_cover_track) {
        s_last_cover_track = cur_track;
        decode_cover(audio_get_cover());
    }

    // Auto-dim: lower contrast after inactivity, without touching the user-chosen level
    uint32_t idle = now - s_last_activity_ms;
    uint8_t dim_level = (uint8_t)std::max((int)CONTRAST_DIM_FLOOR, (int)s_current_contrast / 3);
    uint8_t target = (idle >= DIM_AFTER_MS) ? dim_level : s_current_contrast;
    if (s_applied_contrast != target) {
        s_applied_contrast = target;
        u8g2.setContrast(target);
    }

    u8g2.clearBuffer();

    // Layout (portrait 64x128):
    // y=1..59    cover 56x56 + frame
    // y=70       title baseline (scroll)
    // y=80       artist baseline
    // y=93       time left / right baseline
    // y=96..100  seekbar (4px)
    // y=107..119 4 icons (shuffle | play/pause | repeat | fav)

    // --- Cover (56x56, centered, rounded corners) ---
    static constexpr int CY = COVER_Y;  // 2
    draw_cover();

    // --- Title ---
    std::string title_str = info.title;
    if (title_str.empty()) {
        std::string path = audio_get_current_track();
        size_t slash = path.rfind('/');
        title_str = (slash != std::string::npos) ? path.substr(slash + 1) : path;
        size_t dot = title_str.rfind('.');
        if (dot != std::string::npos) title_str = title_str.substr(0, dot);
    }

    if (title_str != s_last_title) {
        s_last_title      = title_str;
        s_scroll_offset   = 0;
        s_scroll_next_ms  = now + SCROLL_PAUSE_MS;
        s_scroll_paused   = true;
    }

    const int title_y = CY + COVER_SIZE + 12;  // y=70
    u8g2.setFont(u8g2_font_6x10_tf);
    int char_w  = 6;
    int text_px = (int)title_str.size() * char_w;

    if (text_px <= W) {
        u8g2.drawStr((W - text_px) / 2, title_y, title_str.c_str());
    } else {
        if (!s_scroll_paused && now >= s_scroll_next_ms) {
            s_scroll_offset++;
            if (s_scroll_offset > (int)title_str.size() + 3) {
                s_scroll_offset  = 0;
                s_scroll_paused  = true;
                s_scroll_next_ms = now + SCROLL_PAUSE_MS;
            } else {
                s_scroll_next_ms = now + SCROLL_STEP_MS;
            }
        } else if (s_scroll_paused && now >= s_scroll_next_ms) {
            s_scroll_paused  = false;
            s_scroll_next_ms = now + SCROLL_STEP_MS;
        }
        std::string padded = title_str + "   " + title_str;
        u8g2.setClipWindow(0, title_y - 10, W - 1, title_y + 1);
        u8g2.drawStr(-(s_scroll_offset * char_w), title_y, padded.c_str());
        u8g2.setMaxClipWindow();
    }

    // --- Artist ---
    u8g2.setFont(u8g2_font_5x7_tf);
    if (!info.artist.empty()) {
        std::string a = info.artist.size() > 12 ? info.artist.substr(0, 11) + "." : info.artist;
        int aw = (int)a.size() * 5;
        u8g2.drawStr((W - aw) / 2, title_y + 10, a.c_str());
    }

    // --- Seeker / Volume ---
    const int seek_y  = title_y + 23;  // time baseline, y=93
    const int bar_y   = seek_y + 3;    // seekbar top, y=96
    bool show_vol = (now - volume_changed_at) < VOLUME_SHOW_MS;

    if (show_vol) {
        u8g2.setFont(u8g2_font_6x10_tf);
        char vol_buf[8];
        snprintf(vol_buf, sizeof(vol_buf), "VOL %2d", volume);
        int vw = (int)strlen(vol_buf) * 6;
        u8g2.drawStr((W - vw) / 2, seek_y, vol_buf);
        int bar_w = (volume * W) / 18;
        u8g2.drawRFrame(0, bar_y, W, 4, 2);
        if (bar_w > 4) u8g2.drawRBox(0, bar_y, bar_w, 4, 2);
    } else {
        u8g2.setFont(u8g2_font_5x7_tf);
        uint32_t cur = audio_get_current_time();
        uint32_t dur = audio_get_duration();
        draw_time_str(0, seek_y, cur);
        if (dur > 0) {
            char dur_buf[6];
            snprintf(dur_buf, sizeof(dur_buf), "%02lu:%02lu", dur / 60, dur % 60);
            u8g2.drawStr(W - (int)strlen(dur_buf) * 5, seek_y, dur_buf);
        }
        int seek_w = (dur > 0) ? (int)((uint64_t)cur * W / dur) : 0;
        u8g2.drawRFrame(0, bar_y, W, 4, 2);
        if (seek_w > 4) u8g2.drawRBox(0, bar_y, seek_w, 4, 2);
    }

    // --- 4 icons below seeker: shuffle | play/pause | repeat | star ---
    // 4 icons evenly distributed across 64px width.
    // Each icon is 8px wide, placed at centers: W/8, 3*W/8, 5*W/8, 7*W/8 = 8, 24, 40, 56
    const int icon_h    = 12;
    const int icon_w    = 14;  // hit slot width (for toggle background box)
    const int icon_y    = bar_y + 11;
    const int glyph_y   = icon_y - 1;
    const int spacing   = W / 4;  // 16px between centers
    // Centers at spacing/2, spacing/2 + spacing, ... = 8, 24, 40, 56
    const int centers[4] = { spacing/2, spacing/2 + spacing, spacing/2 + spacing*2, spacing/2 + spacing*3 };

    auto draw_toggle = [&](int cx, bool active, auto draw_fn) {
        int slot_x = cx - icon_w / 2;
        int gx     = cx - 4;  // glyph is 8px wide, center it
        if (active) {
            u8g2.drawRBox(slot_x, icon_y, icon_w, icon_h, 2);
            u8g2.setDrawColor(0);
            draw_fn(gx, glyph_y);
            u8g2.setDrawColor(1);
        } else {
            draw_fn(gx, glyph_y);
        }
    };

    draw_toggle(centers[0], shuffle,     [&](int x, int y){ draw_icon_shuffle(x, y); });
    draw_toggle(centers[1], !paused,     [&](int x, int y){ paused ? draw_icon_play(x, y) : draw_icon_pause(x, y); });
    draw_toggle(centers[2], repeat,      [&](int x, int y){ draw_icon_repeat(x, y); });
    draw_toggle(centers[3], is_favorite, [&](int x, int y){ draw_icon_star(x, y); });

    // --- Sleep timer toast: top-left pill with clock icon + countdown ---
    {
        int rem = player_get_sleep_remaining_seconds();
        if (rem >= 0) {
            char lbl[8];
            if (rem >= 3600)     snprintf(lbl, sizeof(lbl), "%dh%02d", rem/3600, (rem%3600)/60);
            else if (rem >= 60)  snprintf(lbl, sizeof(lbl), "%dm", rem/60);
            else                 snprintf(lbl, sizeof(lbl), "%ds", rem);
            int lbl_w = (int)strlen(lbl) * 5;
            int tw = 2 + 8 + 2 + lbl_w + 3;
            int tx = 2;
            int ty = 3;
            int th = 13;
            u8g2.setDrawColor(0);
            u8g2.drawRBox(tx, ty, tw, th, 3);
            u8g2.setDrawColor(1);
            u8g2.drawRFrame(tx, ty, tw, th, 3);
            u8g2.setFont(u8g2_font_open_iconic_all_1x_t);
            u8g2.drawGlyph(tx + 2, ty + 11, 123);  // clock glyph
            u8g2.setFont(u8g2_font_5x7_tf);
            u8g2.drawStr(tx + 12, ty + 10, lbl);
        }
    }

    // --- Toast: dark pill top-right, white icon + text, black border for contrast ---
    if (now < s_speaker_until_ms) {
        const char* lbl = s_speaker_on ? "ON" : "OFF";
        int lbl_w = (int)strlen(lbl) * 5;
        // layout: 2px pad | icon(8px) | 2px gap | text | 3px pad
        int tw = 2 + 8 + 2 + lbl_w + 3;
        int tx = W - tw - 2;
        int ty = 3;
        int th = 13;
        // black filled pill + white border for contrast on any background
        u8g2.setDrawColor(0);
        u8g2.drawRBox(tx, ty, tw, th, 3);
        u8g2.setDrawColor(1);
        u8g2.drawRFrame(tx, ty, tw, th, 3);
        // icon: 8px glyph, baseline = ty + (th+8)/2 centered vertically
        u8g2.setFont(u8g2_font_open_iconic_all_1x_t);
        u8g2.drawGlyph(tx + 2, ty + 11, s_speaker_on ? 277 : 279);
        // text
        u8g2.setFont(u8g2_font_5x7_tf);
        u8g2.drawStr(tx + 12, ty + 10, lbl);
    }

    u8g2.sendBuffer();
}

// Marquee state for the selected menu row
static std::string s_menu_marquee_key;
static int         s_menu_marquee_off   = 0;
static uint32_t    s_menu_marquee_next  = 0;
static bool        s_menu_marquee_pause = true;

// Draw a 5x7 label clipped to [x, x+avail_px]; marquee-scrolls if too long.
static void draw_row_label(const std::string& label, int x, int baseline, int avail_px, bool marquee) {
    u8g2.setFont(u8g2_font_5x7_tf);
    const int char_w = 5;
    int text_px = (int)label.size() * char_w;

    if (text_px <= avail_px) {
        u8g2.drawStr(x, baseline, label.c_str());
        return;
    }

    if (!marquee) {
        int max_chars = avail_px / char_w;
        if (max_chars < 2) return;
        std::string cut = label.substr(0, max_chars - 1) + ".";
        u8g2.drawStr(x, baseline, cut.c_str());
        return;
    }

    uint32_t now = millis();
    if (label != s_menu_marquee_key) {
        s_menu_marquee_key   = label;
        s_menu_marquee_off   = 0;
        s_menu_marquee_pause = true;
        s_menu_marquee_next  = now + 500;
    }
    if (now >= s_menu_marquee_next) {
        if (s_menu_marquee_pause) {
            s_menu_marquee_pause = false;
        } else {
            s_menu_marquee_off++;
            if (s_menu_marquee_off > (int)label.size() + 3) {
                s_menu_marquee_off   = 0;
                s_menu_marquee_pause = true;
                s_menu_marquee_next  = now + 600;
                goto draw;
            }
        }
        s_menu_marquee_next = now + 90;
    }
draw:
    std::string padded = label + "   " + label;
    u8g2.setClipWindow(x, baseline - 8, x + avail_px, baseline + 2);
    u8g2.drawStr(x - s_menu_marquee_off * char_w, baseline, padded.c_str());
    u8g2.setMaxClipWindow();
}

void display_show_menu(const char* title, const char* items[], const MenuIcon icons[], int item_count, int selected_index, bool card_layout, int active_mask, const char* subtitle) {
    if (!render_gate()) return;
    u8g2.clearBuffer();

    // --- Header: centered title ---
    u8g2.setFont(u8g2_font_6x10_tf);
    std::string t = title ? title : "";
    if (t.size() > 10) t = t.substr(0, 9) + ".";
    int tw = (int)t.size() * 6;
    u8g2.drawStr((W - tw) / 2, 9, t.c_str());
    u8g2.drawHLine(0, 12, W);

    if (subtitle && *subtitle) {
        // "SD" label + text, centered together
        u8g2.setFont(u8g2_font_5x7_tf);
        std::string s = subtitle;
        if ((int)s.size() > 11) s = s.substr(0, 10) + ".";
        int text_w = (int)s.size() * 5;
        int total_w = 10 + 2 + text_w;  // "SD" = 2 chars * 5px
        int x0 = (W - total_w) / 2;
        u8g2.drawStr(x0, 22, "SD");
        u8g2.drawStr(x0 + 12, 22, s.c_str());
    }

    if (item_count <= 0 || !items) {
        u8g2.setFont(u8g2_font_5x7_tf);
        u8g2.drawStr(9, 64, "(vide)");
        u8g2.sendBuffer();
        return;
    }

    if (card_layout) {
        // --- Root: large vertical cards, icon on top, label below ---
        const int card_h = 35;
        const int gap    = 3;
        for (int i = 0; i < item_count && i < 3; ++i) {
            int y = 16 + i * (card_h + gap);
            bool selected = (i == selected_index);

            if (selected) {
                u8g2.drawRBox(2, y, W - 4, card_h, 6);
                u8g2.setDrawColor(0);
            } else {
                u8g2.drawRFrame(2, y, W - 4, card_h, 6);
            }

            // 2x icon is 16x16, center it horizontally in card
            draw_menu_icon(icons ? icons[i] : MenuIcon::None, (W - 16) / 2, y + 4, true);
            u8g2.setFont(u8g2_font_6x10_tf);
            std::string label = items[i] ? items[i] : "";
            if (label.size() > 9) label = label.substr(0, 8) + ".";
            int lw = (int)label.size() * 6;
            u8g2.drawStr((W - lw) / 2, y + 30, label.c_str());

            if (selected) u8g2.setDrawColor(1);
        }
        u8g2.sendBuffer();
        return;
    }

    // --- Lists: clean rows, inverted pill on selection ---
    const int row_h   = 16;
    const int visible = 7;
    const int top     = (subtitle && *subtitle) ? 28 : 15;

    bool scrollbar = item_count > visible;
    int  row_w     = scrollbar ? W - 4 : W;

    // Icon column only if at least one row has a real icon
    bool has_icons = false;
    if (icons) {
        for (int i = 0; i < item_count; ++i)
            if (icons[i] != MenuIcon::None) { has_icons = true; break; }
    }
    int text_x = has_icons ? 18 : 5;

    int first = 0;
    if (scrollbar) {
        first = selected_index - 3;
        if (first < 0) first = 0;
        if (first > item_count - visible) first = item_count - visible;
    }
    int last = first + visible;
    if (last > item_count) last = item_count;

    for (int i = first; i < last; ++i) {
        int  y        = top + (i - first) * row_h;
        bool selected = (i == selected_index);
        bool active   = (active_mask & (1 << i)) != 0;

        if (selected) {
            u8g2.drawRBox(0, y, row_w, row_h - 1, 3);
            u8g2.setDrawColor(0);
        }

        if (has_icons) { draw_menu_icon(icons[i], 2, y); u8g2.setFont(u8g2_font_5x7_tf); }

        int avail = row_w - text_x - (active ? 10 : 3);
        draw_row_label(items[i] ? items[i] : "", text_x, y + 11, avail, selected);

        if (active) u8g2.drawDisc(row_w - 6, y + 7, 2);

        if (selected) u8g2.setDrawColor(1);
    }

    // --- Scrollbar ---
    if (scrollbar) {
        int track_h = visible * row_h - 1;
        int thumb_h = track_h * visible / item_count;
        if (thumb_h < 6) thumb_h = 6;
        int thumb_y = top + (track_h - thumb_h) * first / (item_count - visible);
        u8g2.drawVLine(W - 2, top, track_h);
        u8g2.drawBox(W - 3, thumb_y, 3, thumb_h);
    }

    u8g2.sendBuffer();
}
