#pragma once

#include <SD_MMC.h>
#include <vector>
#include <string>
#include <Preferences.h>

extern Preferences preferences;

static constexpr int SD_CLK = 11;
static constexpr int SD_CMD = 12;
static constexpr int SD_D0  = 10;

static constexpr int storage_used  = 0;
static constexpr int storage_free  = 1;
static constexpr int storage_total = 2;

bool        storage_init();
File        storage_open(const char* path);

// Playlist management
bool        storage_load_playlist(const char* dir = "/");
int         storage_remove_duplicates(); // returns number of files deleted
int         storage_playlist_size();
int         storage_current_index();
const char* storage_current_path();
int         storage_find_track(const char* path);
const char* storage_track_path(int index);
int         storage_folder_count();
const char* storage_folder_path(int index);
const char* storage_folder_name(int index);
const char* storage_next();
const char* storage_prev();
const char* storage_goto(int index);
const char* storage_random();
void        storage_save_last_song(const std::string& song);
bool        storage_restore_last_song(std::string& out_path);
void        storage_save_brightness(uint8_t contrast);
uint8_t     storage_restore_brightness(uint8_t default_contrast = 255);
void        storage_save_screen_sleep(int index);
int         storage_restore_screen_sleep(int default_index = 1);
void        storage_save_volume(int volume);
int         storage_restore_volume(int default_volume = -1);
bool        storage_load_favorites();
bool        storage_add_favorite(const std::string& path);
bool        storage_remove_favorite(const std::string& path);
bool        storage_is_favorite(const std::string& path);
int         storage_favorites_count();
const char* storage_favorite_path(int index);
void        storage_set_folder_filter(const char* prefix); // ""=no filter, otherwise only tracks starting with this prefix are included
uint64_t    get_storage_info(int type); // type = storage_used or storage_free
bool        storage_delete_file(const char* path);
bool        storage_delete_songs_if_already_on_card(const std::vector<std::string>& songs); //root and folders