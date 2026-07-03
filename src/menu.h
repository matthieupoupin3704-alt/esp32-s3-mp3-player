#pragma once

#include <cstdint>

enum class MenuIcon : uint8_t {
    None,
    Navigation,
    Lecture,
    Settings,
    Folder,
    Music,
    Clock,
    Brightness,
    Favorite,
    Shuffle,
    Repeat,
    Duplicate,
    Moon,
};


void menu_init();
void menu_open();
bool menu_is_open();
void menu_next();
void menu_prev();
void menu_select();
void menu_back();
void menu_draw();
void menu_favorite();

