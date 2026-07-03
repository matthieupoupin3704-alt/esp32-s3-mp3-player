#include "menu.h"

#include "audio_mod.h"
#include "display.h"
#include "haptic.h"
#include "player.h"
#include "storage.h"

#include <cstring>
#include <string>
#include <vector>

extern U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2;


// ---------------------------------------------------------------------------
// Pages
// ---------------------------------------------------------------------------

enum class PageId : uint8_t {
    Root,
    Navigation,
    Lecture,
    Settings,
    SleepTimer,
    Brightness,
    ScreenSleep,
    AllMusic,
    FolderTracks,
    Favorites,
    Count,
};

// Where "back" leads from each page (Root handled separately: closes the menu)
static PageId parent_of(PageId page) {
    switch (page) {
        case PageId::SleepTimer:   return PageId::Lecture;
        case PageId::Brightness:   return PageId::Settings;
        case PageId::ScreenSleep:  return PageId::Settings;
        case PageId::AllMusic:
        case PageId::FolderTracks: return PageId::Navigation;
        case PageId::Favorites:    return PageId::Navigation;
        default:                   return PageId::Root;
    }
}

static const int SLEEP_MINUTES[]     = {0, 15, 30, 60};
static const uint8_t BRIGHT_LEVELS[] = {60, 120, 180, 255};

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------

static bool        s_open = false;
static PageId      s_page = PageId::Root;
static bool        s_dirty = true;                    // rebuild items on next draw
static int         s_selected[(int)PageId::Count] = {};
static std::string s_folder_path;                     // folder shown in FolderTracks
static int         s_sleep_index        = 0;  // active sleep timer choice
static int         s_bright_index       = 3;  // active brightness choice
static int         s_screen_sleep_index = 1;  // active screen off timeout choice

static const uint32_t SCREEN_SLEEP_MS[] = { 30000, 120000, 300000, 0 };  // 30s, 2min, 5min, never

// Items of the current page, rebuilt by refresh_items()
static std::vector<std::string> s_labels;
static std::vector<MenuIcon>    s_icons;
static std::vector<std::string> s_paths;   // track path per item ("" if none)
static std::vector<const char*> s_cstrs;
static int                      s_active = 0;  // item marked as "current value"

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static std::string track_display_name(const char* path) {
    if (!path || !*path) return "";
    std::string name(path);
    size_t slash = name.find_last_of('/');
    if (slash != std::string::npos) name.erase(0, slash + 1);
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos) name.erase(dot);
    return name;
}

#include <string>
#include <cstdio>
#include <cstdint>

static std::string storage_info_label() {
    uint64_t used = get_storage_info(storage_used);
    uint64_t free = get_storage_info(storage_free);
    uint64_t total = used + free;
    
    char buf[32];
    const uint64_t ONE_MB = 1024 * 1024;
    const uint64_t ONE_GB = 1024 * 1024 * 1024;

    if (total < ONE_GB) {
        double used_mb = (double)used / ONE_MB;
        double total_mb = (double)total / ONE_MB;
        snprintf(buf, sizeof(buf), "%.0f/%.0fMb", used_mb, total_mb);
    }
    else {
        double used_gb = (double)used / ONE_GB;
        double total_gb = (double)total / ONE_GB;
        snprintf(buf, sizeof(buf), "%.1f/%.1fG", used_gb, total_gb);
    }

    return std::string(buf);
}

static void add_item(const char* label, MenuIcon icon, const char* path = "") {
    s_labels.push_back(label);
    s_icons.push_back(icon);
    s_paths.push_back(path);
}

// Add every playlist track whose path starts with `prefix` ("" = all tracks).
// Marks the currently playing track as active.
static void add_tracks(const std::string& prefix) {
    const char* current = storage_current_path();
    for (int i = 0; i < storage_playlist_size(); ++i) {
        const char* path = storage_track_path(i);
        if (!path || !*path) continue;
        if (!prefix.empty() && std::string(path).rfind(prefix, 0) != 0) continue;
        if (current && strcmp(path, current) == 0) s_active = (1 << (int)s_labels.size());
        add_item(track_display_name(path).c_str(), MenuIcon::None, path);
    }
}

static void refresh_items() {
    const char* current = storage_current_path();
    s_labels.clear();
    s_icons.clear();
    s_paths.clear();
    s_cstrs.clear();
    s_active = 0;

    switch (s_page) {
        case PageId::Root:
            add_item("Musiques", MenuIcon::Music);
            add_item("Lecture", MenuIcon::Lecture);
            add_item("Reglages", MenuIcon::Settings);
            break;

        case PageId::Navigation:
            add_item("Tout", MenuIcon::Music);
            for (int i = 0; i < storage_folder_count(); ++i)
                add_item(storage_folder_name(i), MenuIcon::Folder, storage_folder_path(i));
            add_item("Favoris", MenuIcon::Favorite);
            break;

        case PageId::Lecture:
            add_item("Sleep timer", MenuIcon::Clock);
            add_item("Shuffle",     MenuIcon::Shuffle);
            add_item("Repeat",      MenuIcon::Repeat);
            // s_active encodes a bitmask: bit N = item N is toggled on
            s_active = (player_is_shuffling() ? (1 << 1) : 0)
                     | (player_is_repeating() ? (1 << 2) : 0);
            break;

        case PageId::Settings:
            add_item("Brightness",   MenuIcon::Brightness);
            add_item("Screen sleep", MenuIcon::Moon);
            break;

        case PageId::ScreenSleep:
            add_item("30s",    MenuIcon::None);
            add_item("2 min",  MenuIcon::None);
            add_item("5 min",  MenuIcon::None);
            add_item("Never",  MenuIcon::None);
            s_active = (1 << s_screen_sleep_index);
            break;

        case PageId::SleepTimer:
            add_item("Off", MenuIcon::None);
            add_item("15 min", MenuIcon::None);
            add_item("30 min", MenuIcon::None);
            add_item("60 min", MenuIcon::None);
            s_active = (1 << s_sleep_index);
            break;

        case PageId::Brightness:
            add_item("25%", MenuIcon::None);
            add_item("50%", MenuIcon::None);
            add_item("75%", MenuIcon::None);
            add_item("100%", MenuIcon::None);
            s_active = (1 << s_bright_index);
            break;

        case PageId::AllMusic:
            add_tracks("");
            break;

        case PageId::FolderTracks: {
            std::string prefix = s_folder_path;
            if (!prefix.empty() && prefix.back() != '/') prefix += '/';
            add_tracks(prefix);
            break;
        }

        case PageId::Favorites:
            for (int i = 0; i < storage_favorites_count(); i++) {
                const char* path = storage_favorite_path(i);
                if (!path || !*path) continue;
                if (current && strcmp(path, current) == 0) s_active = (1 << (int)s_labels.size());
                add_item(track_display_name(path).c_str(), MenuIcon::None, path);
            }

        case PageId::Count:
            break;
    }

    s_cstrs.reserve(s_labels.size());
    for (auto& label : s_labels) s_cstrs.push_back(label.c_str());

    // Clamp selection to the (possibly new) item count
    int& sel = s_selected[(int)s_page];
    int count = (int)s_labels.size();
    if (count == 0)        sel = 0;
    else if (sel < 0)      sel = 0;
    else if (sel >= count) sel = count - 1;
}

static const char* current_title() {
    switch (s_page) {
        case PageId::Root:         return "Menu";
        case PageId::Navigation:   return "Musiques";
        case PageId::Lecture:      return "Lecture";
        case PageId::Settings:     return "Settings";
        case PageId::SleepTimer:   return "Sleep";
        case PageId::Brightness:   return "Brightness";
        case PageId::ScreenSleep:  return "Screen sleep";
        case PageId::AllMusic:     return "Tout";
        case PageId::Favorites:    return "Favoris";
        case PageId::FolderTracks: {
            static std::string title;
            title = track_display_name(s_folder_path.c_str());
            return title.empty() ? "Dossier" : title.c_str();
        }
        default:                   return "Menu";
    }
}

static void goto_page(PageId page, bool reset_selection = false) {
    s_page = page;
    if (reset_selection) s_selected[(int)s_page] = 0;
    s_dirty = true;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void menu_init() {
    s_open = false;
    s_page = PageId::Root;
    for (int& sel : s_selected) sel = 0;
    s_dirty = true;
    uint8_t saved = storage_restore_brightness();
    for (int i = 0; i < (int)(sizeof(BRIGHT_LEVELS) / sizeof(BRIGHT_LEVELS[0])); ++i)
        if (BRIGHT_LEVELS[i] == saved) { s_bright_index = i; break; }

    s_screen_sleep_index = storage_restore_screen_sleep(1);
    display_set_off_timeout(SCREEN_SLEEP_MS[s_screen_sleep_index]);
}

void menu_open() {
    s_open = true;
    goto_page(PageId::Root, true);
    haptic_click();
}

bool menu_is_open() {
    return s_open;
}

static void close_menu() {
    s_open = false;
    haptic_click();
}

void menu_next() {
    int count = (int)s_labels.size();
    if (count > 0) s_selected[(int)s_page] = (s_selected[(int)s_page] + 1) % count;
}

void menu_prev() {
    int count = (int)s_labels.size();
    if (count > 0) s_selected[(int)s_page] = (s_selected[(int)s_page] - 1 + count) % count;
}

void menu_back() {
    if (s_page == PageId::Root) close_menu();
    else {
        goto_page(parent_of(s_page));
        haptic_click();
    }
}

void menu_select() {
    int sel = s_selected[(int)s_page];
    if (sel < 0 || sel >= (int)s_labels.size()) return;
    haptic_click();

    switch (s_page) {
        case PageId::Root:
            if (sel == 0)      goto_page(PageId::Navigation, true);
            else if (sel == 1) goto_page(PageId::Lecture, true);
            else               goto_page(PageId::Settings, true);
            break;

        case PageId::Navigation:
            if (sel == 0) {
                goto_page(PageId::AllMusic, true);
            } else if (sel == (int)s_labels.size() - 1) {
                goto_page(PageId::Favorites, true);
            }
            else{
                s_folder_path = s_paths[sel];
                goto_page(PageId::FolderTracks, true);
            }
            break;

        case PageId::Lecture:
            if (sel == 0)      goto_page(PageId::SleepTimer, true);
            else if (sel == 1) { player_toggle_shuffle(); s_dirty = true; }
            else               { player_toggle_repeat();  s_dirty = true; }
            break;

        case PageId::Settings:
            if (sel == 0) goto_page(PageId::Brightness, true);
            else          goto_page(PageId::ScreenSleep, true);
            break;

        case PageId::ScreenSleep:
            s_screen_sleep_index = sel;
            display_set_off_timeout(SCREEN_SLEEP_MS[sel]);
            storage_save_screen_sleep(sel);
            s_dirty = true;
            break;

        case PageId::SleepTimer:
            s_sleep_index = sel;
            player_set_sleep_minutes(SLEEP_MINUTES[sel]);
            s_dirty = true;
            break;

        case PageId::Brightness:
            s_bright_index = sel;
            display_set_brightness(BRIGHT_LEVELS[sel]);
            storage_save_brightness(BRIGHT_LEVELS[sel]);
            s_dirty = true;
            break;

        case PageId::AllMusic:

        case PageId::Favorites:

        case PageId::FolderTracks: {
            storage_set_folder_filter(s_page == PageId::FolderTracks ? s_folder_path.c_str() : "");
            const std::string& path = s_paths[sel];
            if (!path.empty()) {
                int idx = storage_find_track(path.c_str());
                if (idx >= 0) storage_goto(idx);
                audio_play(path.c_str());
                close_menu();
            }
            break;
        }

        case PageId::Count:
            break;
    }
}

void menu_draw() {
    if (!s_open) return;
    if (s_dirty) {
        refresh_items();
        s_dirty = false;
    }
    display_show_menu(current_title(),
                      s_cstrs.empty() ? nullptr : s_cstrs.data(),
                      s_icons.empty() ? nullptr : s_icons.data(),
                      (int)s_cstrs.size(),
                      s_selected[(int)s_page],
                      s_page == PageId::Root,
                      s_active,
                      s_page == PageId::Settings ? storage_info_label().c_str() : nullptr);
}

void menu_favorite() {
    const char* current = storage_current_path();
    if (!current || !*current) return;
    if (storage_is_favorite(current)) {
        storage_remove_favorite(current);
        haptic_double_pulse();
    } else {
        storage_add_favorite(current);
        haptic_click();
    }
}
