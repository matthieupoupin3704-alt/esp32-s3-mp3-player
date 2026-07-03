#pragma once

#include <U8g2lib.h>
#include <Wire.h>
#include "audio_mod.h"
#include "menu.h"

bool display_init();
void display_update(const TrackInfo& info, int volume, uint32_t volume_changed_at, bool shuffle, bool repeat, bool paused, bool is_favorite = false);
void display_notify_activity();
bool display_is_asleep();
void display_set_off_timeout(uint32_t ms);
void display_set_brightness(uint8_t contrast);
void display_notify_speaker(bool on);
void display_toast_boot(const char* line1, const char* line2 = nullptr);
// active_mask: bitmask of items drawn with a "current value" marker (0 = none)
void display_show_menu(const char* title, const char* items[], const MenuIcon icons[], int item_count, int selected_index, bool card_layout = false, int active_mask = 0, const char* subtitle = nullptr);