/* Shared by the views (home, devices, takeover). Everything here runs on the LVGL thread. */
#pragma once
#include "data.h"
#include "lvgl.h"

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#define W 480
#define H 320
#define PAD 16

/* palette: dark, calm, one blue accent; device animations bring their own colours */
#define C_BG         0x0d0f13
#define C_CARD       0x161a21
#define C_CARD_PRS   0x1e232c
#define C_CARD_ON    0x223457
#define C_ICONBOX    0x232833
#define C_ICONBOX_ON 0x2e4676
#define C_ICON_ON    0xffd36b
#define C_TEXT       0xf2f3f5
#define C_MUTED      0x9aa1ab
#define C_MUTED_ON   0xb9c6e4
#define C_ACCENT     0x4d7cf5
#define C_TRACK      0x33373f
#define C_GOOD       0x3ecf7a
#define C_WARN       0xf5b341
#define C_BAD        0xef5350

/* icon fonts (Tabler Icons via TinyTTF); NULL when the font file is missing */
extern lv_font_t *icon_s, *icon_m, *icon_l, *icon_xl;
extern model_t m;

const char *utf8(unsigned cp);
unsigned icon_cp(const char *id);           /* dashboard icon id -> code point */
unsigned weather_cp(int code, bool is_day);
const char *weather_text(int code);
struct tm local_tm(double t);               /* in the home's timezone */
void fmt_clock(char *buf, size_t cap, const struct tm *tm);
void fmt_minutes(char *buf, size_t cap, int minutes);

lv_obj_t *box(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t bg, int32_t radius);
lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color);
lv_obj_t *glyph(lv_obj_t *parent, lv_font_t *font, unsigned cp, uint32_t color);
void press_feedback(lv_obj_t *obj, int32_t w, int32_t h);

bool can_switch(const device_t *d);
const device_t *device_by_id(int id);
void show_page(bool devices);

void home_create(lv_obj_t *parent);
void home_update(void);
void home_clock(void);
void devices_create(lv_obj_t *parent);
void devices_update(void);

void takeover_create(lv_obj_t *parent);
void takeover_show(const device_t *d, bool on, int seconds);
void takeover_showcase(const char *which, int seconds);    /* preview the animations without devices */
