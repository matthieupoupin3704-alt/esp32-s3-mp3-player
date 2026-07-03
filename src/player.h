#pragma once

#include <cstdint>

int player_get_volume();

void player_init();
void player_loop();

void player_play_next();
void player_play_prev();
void player_volume_up(int steps);
void player_volume_down(int steps);
void player_toggle_pause();
void player_toggle_speaker();
void player_toggle_shuffle();
void player_toggle_repeat();
void player_set_sleep_minutes(int minutes);
int  player_get_sleep_remaining_seconds(); // -1 if not set

int  player_get_volume();
bool player_is_shuffling();
bool player_is_repeating();
bool player_volume_changed_at(uint32_t& out_ts);

void player_seek(int seconds);
