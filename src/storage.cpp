#include "storage.h"
#include <Arduino.h>
#include <cstring>
#include <map>
#include <algorithm>

static std::vector<std::string> s_playlist;
static std::vector<std::string> s_folders;
static std::vector<std::string> s_folder_names;
static int s_index = 0;
static std::vector<std::string> s_favorites;
static std::string s_filter_prefix = ""; // ""=no filter, otherwise only tracks starting with this prefix are included
static int s_filter_start = -1; // index of the first track in the playlist that matches the filter prefix
static int s_filter_end = -1; // index of the last track in the playlist that matches the filter prefix, or -1 if no filter is applied

Preferences preferences;

static std::string join_path(const std::string& base, const char* name) {
    if (!name || !*name) return base;
    std::string child(name);
    if (!child.empty() && child.front() == '/') return child;
    if (base.empty() || base == "/") return std::string("/") + child;
    return base + "/" + child;
}

static std::string leaf_name(const std::string& path) {
    size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) return path;
    if (slash + 1 >= path.size()) return path;
    return path.substr(slash + 1);
}

static bool is_mp3_file(const char* name) {
    if (!name) return false;
    String filename = String(name);
    filename.toLowerCase();
    return filename.endsWith(".mp3") && !filename.startsWith("._");
}

static bool scan_directory(const std::string& dir, bool collect_root_folders) {
    File root = SD_MMC.open(dir.c_str());
    if (!root || !root.isDirectory()) {
        return false;
    }

    bool has_tracks = false;
    File entry = root.openNextFile();
    while (entry) {
        const char* entry_name = entry.name();
        std::string child_path = join_path(dir, entry_name);

        if (entry.isDirectory()) {
            bool child_has_tracks = scan_directory(child_path, false);
            if (collect_root_folders && dir == "/" && child_has_tracks) {
                s_folders.push_back(child_path);
                s_folder_names.push_back(leaf_name(child_path));
            }
            has_tracks = has_tracks || child_has_tracks;
        } else if (is_mp3_file(entry_name)) {
            s_playlist.push_back(child_path);
            has_tracks = true;
        }

        entry = root.openNextFile();
    }

    return has_tracks;
}

bool storage_init() {
    if (!SD_MMC.setPins(SD_CLK, SD_CMD, SD_D0)) {
        Serial.println("SD_MMC.setPins() failed");
        return false;
    }
    return SD_MMC.begin("/sdcard", true, false, 40000000, 5);
}

File storage_open(const char* path) {
    return SD_MMC.open(path);
}

bool storage_load_playlist(const char* dir) {
    s_playlist.clear();
    s_index = 0;
    const bool collect_root_folders = (strcmp(dir, "/") == 0);
    if (collect_root_folders) {
        s_folders.clear();
        s_folder_names.clear();
    }

    if (!scan_directory(dir, collect_root_folders)) {
        Serial.printf("Failed to open directory or no tracks found: %s\n", dir);
        return false;
    }

    Serial.printf("%d MP3 files found\n", s_playlist.size());
    return !s_playlist.empty();
}

static std::string stem(const std::string& path) {
    size_t slash = path.find_last_of('/');
    std::string name = (slash == std::string::npos) ? path : path.substr(slash + 1);
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos) name = name.substr(0, dot);
    return name;
}

static int path_depth(const std::string& path) {
    int d = 0;
    for (char c : path) if (c == '/') d++;
    return d;
}

int storage_remove_duplicates() {
    // Group playlist entries by stem (filename without extension)
    std::map<std::string, std::vector<std::string>> groups;
    for (auto& p : s_playlist) groups[stem(p)].push_back(p);

    std::vector<std::string> to_delete;

    for (auto& kv : groups) {
        auto& paths = kv.second;
        if (paths.size() <= 1) continue;

        // Score each path: higher = better to keep
        // depth > 1 (in a subfolder/playlist) wins over root files (depth == 1)
        // Among equal depth, newer file (higher mtime) wins
        std::string best = paths[0];
        int best_depth = path_depth(best);
        time_t best_mtime = 0;
        {
            File f = SD_MMC.open(best.c_str());
            if (f) { best_mtime = f.getLastWrite(); f.close(); }
        }

        for (size_t i = 1; i < paths.size(); i++) {
            int d = path_depth(paths[i]);
            time_t mtime = 0;
            {
                File f = SD_MMC.open(paths[i].c_str());
                if (f) { mtime = f.getLastWrite(); f.close(); }
            }
            // prefer deeper (playlist) over shallower (root)
            if (d > best_depth || (d == best_depth && mtime > best_mtime)) {
                best = paths[i];
                best_depth = d;
                best_mtime = mtime;
            }
        }

        for (auto& p : paths) {
            if (p != best) to_delete.push_back(p);
        }
    }

    for (auto& p : to_delete) {
        Serial.printf("Removing duplicate: %s\n", p.c_str());
        SD_MMC.remove(p.c_str());
        s_playlist.erase(std::remove(s_playlist.begin(), s_playlist.end(), p), s_playlist.end());
    }

    if (!to_delete.empty())
        Serial.printf("%d duplicate(s) removed\n", (int)to_delete.size());
    return (int)to_delete.size();
}

int storage_playlist_size() {
    return (int)s_playlist.size();
}

int storage_current_index() {
    return s_index;
}

const char* storage_current_path() {
    if (s_playlist.empty()) return "";
    return s_playlist[s_index].c_str();
}

int storage_find_track(const char* path) {
    if (!path || !*path) return -1;
    for (int i = 0; i < (int)s_playlist.size(); ++i) {
        if (s_playlist[i] == path) return i;
    }
    return -1;
}

const char* storage_track_path(int index) {
    if (s_playlist.empty()) return "";
    if (index < 0 || index >= (int)s_playlist.size()) return "";
    return s_playlist[index].c_str();
}

int storage_folder_count() {
    return (int)s_folders.size();
}

const char* storage_folder_path(int index) {
    if (index < 0 || index >= (int)s_folders.size()) return "";
    return s_folders[index].c_str();
}

const char* storage_folder_name(int index) {
    if (index < 0 || index >= (int)s_folder_names.size()) return "";
    return s_folder_names[index].c_str();
}

const char* storage_next() {
    if (s_playlist.empty()) return "";
    // If no filter is active, just go to next track
    if (s_filter_prefix.empty() || s_filter_start < 0 || s_filter_end < 0) {
        s_index = (s_index + 1) % (int)s_playlist.size();
        return s_playlist[s_index].c_str();
    }

    // Within filtered range
    if (s_index < s_filter_start) s_index = s_filter_start - 1;
    s_index++;
    if (s_index <= s_filter_end) {
        return s_playlist[s_index].c_str();
    }

    // Exceeded filter range: clear filter and continue normally from next track
    s_filter_prefix.clear();
    s_filter_start = -1;
    s_filter_end = -1;
    s_index = s_index % (int)s_playlist.size();
    return s_playlist[s_index].c_str();
}

const char* storage_prev() {
    if (s_playlist.empty()) return "";

    if (s_filter_prefix.empty() || s_filter_start < 0 || s_filter_end < 0) {
        s_index = (s_index - 1 + (int)s_playlist.size()) % (int)s_playlist.size();
        return s_playlist[s_index].c_str();
    }

    if (s_index > s_filter_end) s_index = s_filter_end + 1;
    if (s_index <= s_filter_start) s_index = s_filter_end + 1;

    s_index--;
    if (s_index >= s_filter_start && s_index <= s_filter_end) {
        return s_playlist[s_index].c_str();
    }

    s_index = s_filter_end;
    return s_playlist[s_index].c_str();
}

const char* storage_goto(int index) {
    if (s_playlist.empty()) return "";
    s_index = index % (int)s_playlist.size();
    return s_playlist[s_index].c_str();
}

const char* storage_random() {
    if (s_playlist.empty()) return "";
    if (!s_filter_prefix.empty() && s_filter_start >= 0 && s_filter_end >= s_filter_start) {
        s_index = random(s_filter_start, s_filter_end + 1);
    } else {
        s_index = random(0, (int)s_playlist.size());
    }
    return s_playlist[s_index].c_str();
}

void storage_save_last_song(const std::string& song) {
    preferences.begin("player", false);
    preferences.putString("last_song", song.c_str());
    preferences.end();
}

bool storage_restore_last_song(std::string& out_path) {
    preferences.begin("player", true);
    String song = preferences.getString("last_song", "");
    preferences.end();

    if (song.isEmpty()) return false;

    int idx = storage_find_track(song.c_str());
    if (idx < 0) return false;  // track no longer on the card

    s_index = idx;
    out_path = song.c_str();
    return true;
}

void storage_save_brightness(uint8_t contrast) {
    preferences.begin("player", false);
    preferences.putUChar("brightness", contrast);
    preferences.end();
}

uint8_t storage_restore_brightness(uint8_t default_contrast) {
    preferences.begin("player", true);
    uint8_t contrast = preferences.getUChar("brightness", default_contrast);
    preferences.end();
    return contrast;
}

void storage_save_screen_sleep(int index) {
    preferences.begin("player", false);
    preferences.putInt("scrslp_idx", index);
    preferences.end();
}

int storage_restore_screen_sleep(int default_index) {
    preferences.begin("player", true);
    int idx = preferences.getInt("scrslp_idx", default_index);
    preferences.end();
    return idx;
}

void storage_save_volume(int volume) {
    preferences.begin("player", false);
    preferences.putInt("volume", volume);
    preferences.end();
}

int storage_restore_volume(int default_volume) {
    preferences.begin("player", true);
    int volume = preferences.getInt("volume", default_volume);
    preferences.end();
    return volume;
}

bool storage_load_favorites() {
    File file = SD_MMC.open("/favorites.txt");
    if (!file) {
        Serial.println("No favorites.txt found");
        return false;
    }
    else {
        while (file.available()) {
            String line = file.readStringUntil('\n');
            line.trim(); // Remove whitespace and newline characters
            if (line.length() > 0) {
                s_favorites.push_back(line.c_str());
            }
        }
        file.close();
        return true;
    }
}

bool storage_add_favorite(const std::string& path) {
    if (!storage_is_favorite(path)) {
        s_favorites.push_back(path);
        File file = SD_MMC.open("/favorites.txt", FILE_APPEND);
        if (file) {
            file.println(path.c_str());
            file.close();
        }
        return true;
    }
    return false;
}

bool storage_remove_favorite(const std::string& path) {
    auto it = std::find(s_favorites.begin(), s_favorites.end(), path);
    if (it != s_favorites.end()) {
        s_favorites.erase(it);
        File file = SD_MMC.open("/favorites.txt", FILE_WRITE);
        if (file) {
            for (const auto& favorite : s_favorites) {
                file.println(favorite.c_str());
            }
            file.close();
        }
        return true;
    }
    return false;
}

bool storage_is_favorite(const std::string& path) {
    return std::find(s_favorites.begin(), s_favorites.end(), path) != s_favorites.end();
}

int storage_favorites_count() {
    return (int)s_favorites.size();
}

const char* storage_favorite_path(int index) {
    if (index < 0 || index >= (int)s_favorites.size()) return "";
    return s_favorites[index].c_str();
}

void storage_set_folder_filter(const char* prefix) {
    // set prefix
    s_filter_prefix = prefix ? prefix : "";
    s_filter_start = -1;
    s_filter_end = -1;
    // find first and last matching indices
    for (int i = 0; i < (int)s_playlist.size(); ++i) {
        if (!s_filter_prefix.empty() && s_playlist[i].rfind(s_filter_prefix, 0) == 0) { // starts with prefix
            if (s_filter_start == -1) s_filter_start = i;
            s_filter_end = i;
        }
    }
    // start from first match if any
    if (s_filter_start != -1) {
        s_index = s_filter_start;
    }
}

uint64_t get_storage_info(int type) {
    if (type == storage_used) {
            return SD_MMC.usedBytes();
        }
    else if (type == storage_free) {
            return (SD_MMC.totalBytes() - SD_MMC.usedBytes());
        }
    else if (type == storage_total) {
            return SD_MMC.totalBytes();
        }
    return 0; // invalid type
}

bool storage_delete_file(const char* path) {
    if (!path || !*path) return false;
    return SD_MMC.remove(path);
}

bool storage_delete_songs_if_already_on_card(const std::vector<std::string>& songs) {
    bool deleted_any = false;

    for (const auto& song : songs) {
        std::string target_leaf = leaf_name(song);
        int match_idx = -1;
        bool found_in_playlist_folder = false;
        for (int i = 0; i < (int)s_playlist.size(); ++i) {
            if (leaf_name(s_playlist[i]) == target_leaf) {
                if (s_playlist[i].rfind("/playlists/", 0) == 0) {
                    match_idx = i;
                    found_in_playlist_folder = true;
                    break;
                }
                match_idx = i;
            }
        }
        if (match_idx >= 0) {
            std::string path_to_delete = s_playlist[match_idx];
            if (storage_delete_file(path_to_delete.c_str())) {
                Serial.printf("Deleted existing song: %s\n", path_to_delete.c_str());
                deleted_any = true;
            } else {
                Serial.printf("Failed to delete existing song: %s\n", path_to_delete.c_str());
            }
        }
    }
    return deleted_any;
}