#pragma once
#include <stdbool.h>

/* Builds the home screen. icon_font: path to tabler-icons.ttf (falls back to built-in symbols).
   sleep_s: blank the screen after this many idle seconds (0 = never). */
void ui_create(const char *icon_font, int sleep_s);

/* Preview: play the device animations ("all" or an icon id such as "fan"). */
void takeover_showcase(const char *which, int seconds);
bool takeover_active(void);
void ui_show_devices(void);
