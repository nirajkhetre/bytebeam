/* Core: shared helpers, page switching, change detection, toasts and screen sleep. */
#include "ui.h"
#include "ui_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

lv_font_t *icon_s, *icon_m, *icon_l, *icon_xl;
model_t m;

static unsigned seen, shown_message;
static lv_obj_t *home_root, *dev_root, *toast, *cover;
static int cli_sleep_ms;
static bool have_baseline;
static struct { int id; bool on, online; } prev[MAX_DEVICES];
static int prev_count;

/* ---------- helpers ---------- */

const char *utf8(unsigned cp)
{
    static char buf[8][4];
    static int i;
    char *b = buf[i++ & 7];
    b[0] = (char)(0xE0 | (cp >> 12));
    b[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    b[2] = (char)(0x80 | (cp & 0x3F));
    b[3] = 0;
    return b;
}

unsigned icon_cp(const char *id)
{
    static const struct { const char *id; unsigned cp; } map[] = {
        {"lamp-desk", 0xf09e}, {"lightbulb", 0xea51}, {"lamp-floor", 0xefab}, {"moon-star", 0xece7},
        {"fan", 0xeec4}, {"tv", 0xea8d}, {"plug", 0xebd9}, {"speaker", 0xea8b}, {"coffee", 0xef0e},
        {"snowflake", 0xec0b}, {"monitor", 0xea89}, {"power", 0xeb0d},
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) if (strcmp(map[i].id, id) == 0) return map[i].cp;
    return 0xeb0d;
}

unsigned weather_cp(int c, bool day)
{
    if (c <= 1) return day ? 0xeb30 : 0xeaf8;         /* sun / moon */
    if (c <= 3) return 0xea76;                         /* cloud */
    if (c == 45 || c == 48) return 0xecd9;             /* fog */
    if ((c >= 71 && c <= 77) || c == 85 || c == 86) return 0xea73;
    if (c >= 95) return 0xea74;                        /* storm */
    return 0xea72;                                     /* drizzle, rain, showers */
}

const char *weather_text(int c)
{
    if (c == 0) return "Clear";
    if (c == 1) return "Mostly clear";
    if (c == 2) return "Partly cloudy";
    if (c == 3) return "Overcast";
    if (c == 45 || c == 48) return "Fog";
    if (c >= 51 && c <= 57) return "Drizzle";
    if (c >= 61 && c <= 67) return "Rain";
    if (c >= 71 && c <= 77) return "Snow";
    if (c >= 80 && c <= 82) return "Showers";
    if (c == 85 || c == 86) return "Snow showers";
    if (c >= 95) return "Thunderstorm";
    return "";
}

struct tm local_tm(double t)
{
    time_t s = (time_t)t;
    struct tm out;
    if (m.has_offset) { s += m.utc_offset; out = *gmtime(&s); }
    else out = *localtime(&s);
    return out;
}

void fmt_clock(char *buf, size_t cap, const struct tm *tm)
{
    int h = tm->tm_hour % 12;
    snprintf(buf, cap, "%d:%02d %s", h ? h : 12, tm->tm_min, tm->tm_hour < 12 ? "am" : "pm");
}

void fmt_minutes(char *buf, size_t cap, int minutes)
{
    if (minutes < 60) snprintf(buf, cap, "%dm", minutes);
    else snprintf(buf, cap, "%dh %02dm", minutes / 60, minutes % 60);
}

lv_obj_t *box(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t bg, int32_t radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, "");
    return l;
}

lv_obj_t *glyph(lv_obj_t *parent, lv_font_t *font, unsigned cp, uint32_t color)
{
    lv_obj_t *l = label(parent, font ? font : &lv_font_montserrat_16, color);
    lv_label_set_text(l, font ? utf8(cp) : LV_SYMBOL_POWER);
    return l;
}

void press_feedback(lv_obj_t *o, int32_t w, int32_t h)
{
    static lv_style_transition_dsc_t tr;
    static const lv_style_prop_t props[] = { LV_STYLE_TRANSFORM_SCALE_X, LV_STYLE_TRANSFORM_SCALE_Y, 0 };
    lv_style_transition_dsc_init(&tr, props, lv_anim_path_ease_out, 90, 0, NULL);
    lv_obj_set_style_transform_pivot_x(o, w / 2, 0);
    lv_obj_set_style_transform_pivot_y(o, h / 2, 0);
    lv_obj_set_style_transform_scale(o, 244, LV_STATE_PRESSED);  /* a small press, redrawn in that card only */
    lv_obj_set_style_transition(o, &tr, 0);
    lv_obj_set_clickable(o, true);
}

const device_t *device_by_id(int id)
{
    for (int i = 0; i < m.count; i++) if (m.dev[i].id == id) return &m.dev[i];
    return NULL;
}

bool can_switch(const device_t *d)
{
    return d && d->online && !d->pending && m.reachable;
}

void ui_show_devices(void) { show_page(true); }

void show_page(bool devices)
{
    lv_obj_set_hidden(dev_root, !devices);
    lv_obj_set_hidden(home_root, devices);
}

/* ---------- change detection: animate switches from any source ---------- */

static void detect_changes(void)
{
    if (!m.reachable) return;
    for (int i = 0; i < m.count; i++) {
        const device_t *d = &m.dev[i];
        int k = 0;
        while (k < prev_count && prev[k].id != d->id) k++;
        bool changed = k < prev_count && prev[k].online && d->online && prev[k].on != d->on;
        if (have_baseline && changed && (!m.has_cfg || m.cfg.takeover))
            takeover_show(d, d->on, m.has_cfg && m.cfg.takeover_s ? m.cfg.takeover_s : 5);
        if (k == prev_count && prev_count < MAX_DEVICES) prev_count++;
        prev[k].id = d->id;
        prev[k].on = d->on;
        prev[k].online = d->online;
    }
    have_baseline = true;                      /* never animate what was already on at start-up */
}

/* ---------- toast and sleep ---------- */

static void toast_hide(lv_timer_t *t)
{
    (void)t;
    lv_obj_set_hidden(toast, true);
}

static void toast_show(const char *text)
{
    lv_label_set_text(lv_obj_get_child(toast, 0), text);
    lv_obj_set_hidden(toast, false);
    lv_timer_t *t = lv_timer_create(toast_hide, 4000, NULL);
    lv_timer_set_repeat_count(t, 1);
}

static void backlight(bool on)
{
#ifndef BYTEBEAM_SIM
    /* Best effort: many SPI screens have a fixed backlight, then the black cover is all we can do. */
    FILE *f = popen("ls /sys/class/backlight 2>/dev/null | head -1", "r");
    char name[64] = "";
    if (f) { if (fgets(name, sizeof name, f)) name[strcspn(name, "\n")] = 0; pclose(f); }
    if (!name[0]) return;
    char path[128];
    snprintf(path, sizeof path, "/sys/class/backlight/%s/bl_power", name);
    FILE *b = fopen(path, "w");
    if (b) { fputs(on ? "0" : "4", b); fclose(b); }
#else
    (void)on;
#endif
}

static void wake(lv_event_t *e)
{
    (void)e;
    lv_obj_set_hidden(cover, true);            /* the waking tap switches nothing */
    backlight(true);
    lv_display_trigger_activity(NULL);
}

static void tick(lv_timer_t *t)
{
    (void)t;
    if (data_snapshot(&m, &seen)) {
        detect_changes();
        home_update();
        devices_update();
        if (m.message_version != shown_message) {
            if (shown_message) toast_show(m.message);
            shown_message = m.message_version;
        }
    }
    home_clock();

    uint32_t idle = lv_display_get_inactive_time(NULL);
    if (!lv_obj_is_hidden(dev_root) && idle > 45000) show_page(false);   /* drift back home */
    int sleep_ms = m.has_cfg ? m.cfg.sleep_min * 60000 : cli_sleep_ms;
    if (sleep_ms && lv_obj_is_hidden(cover) && idle > (uint32_t)sleep_ms) {
        lv_obj_set_hidden(cover, false);
        backlight(false);
    }
}

/* ---------- build ---------- */

static void *font_data;
static long font_len;

static lv_font_t *load_icons(const char *path, int size)
{
    if (!font_data) {
        FILE *f = path ? fopen(path, "rb") : NULL;
        if (!f) return NULL;
        fseek(f, 0, SEEK_END);
        font_len = ftell(f);
        fseek(f, 0, SEEK_SET);
        font_data = malloc((size_t)font_len);
        if (!font_data || fread(font_data, 1, (size_t)font_len, f) != (size_t)font_len) {
            fclose(f); free(font_data); font_data = NULL; return NULL;
        }
        fclose(f);
    }
    return lv_tiny_ttf_create_data(font_data, (size_t)font_len, size);
}

void ui_create(const char *icon_font, int sleep_s)
{
    cli_sleep_ms = sleep_s * 1000;
    icon_s = load_icons(icon_font, 14);
    if (icon_s) { icon_m = load_icons(icon_font, 20); icon_l = load_icons(icon_font, 26); icon_xl = load_icons(icon_font, 54); }
    else LV_LOG_WARN("icon font not found at %s; using built-in symbols", icon_font ? icon_font : "(none)");

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(scr, false);

    home_root = box(scr, 0, 0, W, H, C_BG, 0);
    dev_root = box(scr, 0, 0, W, H, C_BG, 0);
    home_create(home_root);
    devices_create(dev_root);
    show_page(false);
    takeover_create(scr);

    toast = box(lv_layer_top(), PAD, 0, W - 2 * PAD, LV_SIZE_CONTENT, 0x3a1d1f, 10);
    lv_obj_align(toast, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_pad_all(toast, 10, 0);
    lv_obj_t *tl = label(toast, &lv_font_montserrat_14, 0xf6c9c9);
    lv_obj_set_width(tl, LV_PCT(100));
    lv_label_set_long_mode(tl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_hidden(toast, true);

    cover = box(lv_layer_top(), 0, 0, W, H, 0x000000, 0);
    lv_obj_set_clickable(cover, true);
    lv_obj_set_hidden(cover, true);
    lv_obj_add_event_cb(cover, wake, LV_EVENT_CLICKED, NULL);

    lv_timer_create(tick, 150, NULL);
    tick(NULL);
}
