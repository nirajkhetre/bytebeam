/* Ambient home: clock, weather, status and the widgets chosen in the web dashboard. */
#include "ui_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROW_Y 166
#define ROW_H 140

typedef struct {
    char kind[24];
    int dev_id;                                   /* quick:<id> */
    lv_obj_t *card, *iconbox, *ic, *title, *value, *detail, *spinner;
    int32_t w;
} widget_t;

static lv_obj_t *lbl_time, *lbl_ampm, *lbl_date, *lbl_greet;
static lv_obj_t *status_pill, *status_dot, *status_text;
static lv_obj_t *wx_card, *wx_icon, *wx_temp, *wx_cond, *wx_hilo, *wx_place, *wx_hint;
static lv_obj_t *row;
static widget_t widgets[3];
static int widget_count = -1;
static char widget_key[80];
static int last_minute = -1;

/* ---------- widgets ---------- */

static void widget_clicked(lv_event_t *e)
{
    widget_t *w = lv_event_get_user_data(e);
    if (w->dev_id) {
        const device_t *d = device_by_id(w->dev_id);
        if (can_switch(d)) data_request_switch(d->id, !d->on);
    } else {
        show_page(true);
    }
}

static void widget_build(widget_t *w, lv_obj_t *parent, int32_t x, int32_t width, const char *kind)
{
    memset(w, 0, sizeof *w);
    snprintf(w->kind, sizeof w->kind, "%s", kind);
    w->w = width;
    if (strncmp(kind, "quick:", 6) == 0) w->dev_id = atoi(kind + 6);

    w->card = box(parent, x, 0, width, ROW_H, C_CARD, 18);
    lv_obj_set_style_pad_all(w->card, 0, 0);
    if (w->dev_id || strcmp(kind, "on_now") == 0) {
        press_feedback(w->card, width, ROW_H);
        lv_obj_add_event_cb(w->card, widget_clicked, LV_EVENT_CLICKED, w);
    }

    w->iconbox = box(w->card, 12, 12, 34, 34, C_ICONBOX, 11);
    w->ic = glyph(w->iconbox, icon_m, 0xeb0d, C_MUTED);
    lv_obj_center(w->ic);

    w->title = label(w->card, &lv_font_montserrat_12, C_MUTED);
    lv_obj_set_pos(w->title, 54, 21);
    lv_obj_set_width(w->title, width - 64);
    lv_label_set_long_mode(w->title, LV_LABEL_LONG_MODE_DOTS);

    w->value = label(w->card, w->dev_id ? &lv_font_montserrat_16 : &lv_font_montserrat_24, C_TEXT);
    lv_obj_set_pos(w->value, 14, w->dev_id ? 58 : 62);
    lv_obj_set_width(w->value, width - 26);
    lv_label_set_long_mode(w->value, LV_LABEL_LONG_MODE_DOTS);
    if (w->dev_id) lv_obj_set_height(w->value, 40);

    w->detail = label(w->card, &lv_font_montserrat_12, C_MUTED);
    lv_obj_set_pos(w->detail, 14, w->dev_id ? 104 : 98);
    lv_obj_set_size(w->detail, width - 26, 30);
    lv_label_set_long_mode(w->detail, LV_LABEL_LONG_MODE_DOTS);

    if (w->dev_id) {
        w->spinner = lv_spinner_create(w->card);
        lv_spinner_set_anim_params(w->spinner, 900, 240);
        lv_obj_set_size(w->spinner, 20, 20);
        lv_obj_align(w->spinner, LV_ALIGN_TOP_RIGHT, -12, 18);
        lv_obj_set_style_arc_width(w->spinner, 3, LV_PART_MAIN);
        lv_obj_set_style_arc_width(w->spinner, 3, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(w->spinner, lv_color_hex(C_TRACK), LV_PART_MAIN);
        lv_obj_set_style_arc_color(w->spinner, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
        lv_obj_set_clickable(w->spinner, false);
        lv_obj_set_hidden(w->spinner, true);
    }
}

static void set_icon(widget_t *w, unsigned cp, uint32_t color, uint32_t box_bg)
{
    lv_label_set_text(w->ic, icon_m ? utf8(cp) : LV_SYMBOL_POWER);
    lv_obj_set_style_text_color(w->ic, lv_color_hex(color), 0);
    lv_obj_set_style_bg_color(w->iconbox, lv_color_hex(box_bg), 0);
}

static void widget_update(widget_t *w)
{
    char buf[160];
    if (w->dev_id) {
        const device_t *d = device_by_id(w->dev_id);
        bool on = d && d->online && d->on;
        lv_obj_set_style_bg_color(w->card, lv_color_hex(on ? C_CARD_ON : C_CARD), 0);
        lv_obj_set_style_opa(w->card, d && d->online ? LV_OPA_COVER : LV_OPA_60, 0);
        set_icon(w, d ? icon_cp(d->icon) : 0xeb0d, on ? C_ICON_ON : C_MUTED, on ? C_ICONBOX_ON : C_ICONBOX);
        lv_label_set_text(w->title, d ? d->room : "");
        lv_label_set_text(w->value, d ? d->name : "Removed device");
        lv_obj_set_style_text_color(w->title, lv_color_hex(on ? C_MUTED_ON : C_MUTED), 0);
        lv_obj_set_style_text_color(w->detail, lv_color_hex(on ? C_MUTED_ON : C_MUTED), 0);
        lv_obj_set_hidden(w->spinner, !(d && d->pending));
        if (!d) buf[0] = 0;
        else if (d->pending) snprintf(buf, sizeof buf, "Switching...");
        else if (!d->online) snprintf(buf, sizeof buf, "Unavailable");
        else snprintf(buf, sizeof buf, on ? "On, tap to turn off" : "Off, tap to turn on");
        lv_label_set_text(w->detail, buf);
        return;
    }

    if (strcmp(w->kind, "on_now") == 0) {
        int n = 0;
        size_t len = 0;
        buf[0] = 0;
        for (int i = 0; i < m.count; i++) {
            const device_t *d = &m.dev[i];
            if (!(d->online && d->on)) continue;
            len += (size_t)snprintf(buf + len, len < sizeof buf ? sizeof buf - len : 0, "%s%s", n ? ", " : "", d->name);
            n++;
        }
        set_icon(w, 0xeb0d, n ? C_ICON_ON : C_MUTED, n ? C_ICONBOX_ON : C_ICONBOX);
        lv_label_set_text(w->title, "On now");
        char v[24];
        snprintf(v, sizeof v, n ? "%d on" : "All off", n);
        lv_label_set_text(w->value, v);
        lv_label_set_text(w->detail, n ? buf : "Tap for devices");
    } else if (strcmp(w->kind, "next_schedule") == 0) {
        set_icon(w, 0xea70, 0x8fb0ff, C_ICONBOX);
        lv_label_set_text(w->title, "Next");
        if (m.has_next) {
            struct tm tm = local_tm(m.next_at);
            char hhmm[16], v[32];
            fmt_clock(hhmm, sizeof hhmm, &tm);
            if (m.next_at - time(NULL) > 20 * 3600) {
                char day[8];
                strftime(day, sizeof day, "%a", &tm);
                snprintf(v, sizeof v, "%s %s", day, hhmm);
            } else snprintf(v, sizeof v, "%s", hhmm);
            lv_label_set_text(w->value, v);
            lv_label_set_text(w->detail, m.next_label);
        } else {
            lv_label_set_text(w->value, "Nothing");
            lv_label_set_text(w->detail, "No schedules set");
        }
    } else if (strcmp(w->kind, "usage_today") == 0) {
        int total = 0, best = -1;
        for (int i = 0; i < m.count; i++) {
            total += m.dev[i].usage_min;
            if (best < 0 || m.dev[i].usage_min > m.dev[best].usage_min) best = i;
        }
        set_icon(w, 0xea59, 0x7fd6a4, C_ICONBOX);
        lv_label_set_text(w->title, "Today");
        char v[24];
        fmt_minutes(v, sizeof v, total);
        lv_label_set_text(w->value, v);
        if (best >= 0 && m.dev[best].usage_min) snprintf(buf, sizeof buf, "Most on: %s", m.dev[best].name);
        else snprintf(buf, sizeof buf, "Nothing on yet");
        lv_label_set_text(w->detail, buf);
    } else if (strcmp(w->kind, "controllers") == 0) {
        set_icon(w, m.online ? 0xeb52 : 0xecfa, m.online ? C_GOOD : C_WARN, C_ICONBOX);
        lv_label_set_text(w->title, "Controllers");
        lv_label_set_text(w->value, !m.reachable ? "No link" : m.online ? "Online" : "Offline");
        snprintf(buf, sizeof buf, "%d connected", m.controllers);
        lv_label_set_text(w->detail, buf);
    }
}

static void widgets_sync(void)
{
    char key[80] = "";
    int n = m.has_cfg ? m.cfg.widget_count : 3;
    static const char *defaults[3] = {"on_now", "next_schedule", "usage_today"};
    const char *kinds[3];
    for (int i = 0; i < n; i++) {
        kinds[i] = m.has_cfg ? m.cfg.widgets[i] : defaults[i];
        strncat(key, kinds[i], sizeof key - strlen(key) - 2);
        strcat(key, "|");
    }
    if (n != widget_count || strcmp(key, widget_key) != 0) {         /* layout changed in the dashboard */
        lv_obj_clean(row);
        widget_count = n;
        snprintf(widget_key, sizeof widget_key, "%s", key);
        int32_t gap = 11, width = n ? (W - 2 * PAD - gap * (n - 1)) / n : 0;
        for (int i = 0; i < n; i++) widget_build(&widgets[i], row, i * (width + gap), width, kinds[i]);
    }
    for (int i = 0; i < widget_count; i++) widget_update(&widgets[i]);
}

/* ---------- hero ---------- */

static uint32_t weather_color(int c, bool day)
{
    if (c <= 1) return day ? 0xffcc4d : 0xc9d4ff;
    if (c <= 3) return 0xb9c2d0;
    if (c == 45 || c == 48) return 0xaab2bd;
    if ((c >= 71 && c <= 77) || c == 85 || c == 86) return 0xdff3ff;
    if (c >= 95) return 0xc4a7ff;
    return 0x7ab8ff;
}

static void weather_update(void)
{
    bool enabled = !m.has_cfg || m.cfg.weather;
    lv_obj_set_hidden(wx_card, !enabled);
    if (!enabled) return;
    const weather_t *x = &m.weather;
    bool show = x->has;
    lv_obj_set_hidden(wx_hint, show);
    lv_obj_set_hidden(wx_icon, !show);
    lv_obj_set_hidden(wx_temp, !show);
    lv_obj_set_hidden(wx_cond, !show);
    lv_obj_set_hidden(wx_hilo, !show);
    lv_obj_set_hidden(wx_place, !show);
    if (!show) return;
    char buf[64];
    lv_label_set_text(wx_icon, icon_xl ? utf8(weather_cp(x->code, x->is_day)) : "");
    lv_obj_set_style_text_color(wx_icon, lv_color_hex(weather_color(x->code, x->is_day)), 0);
    snprintf(buf, sizeof buf, "%d\xC2\xB0", (int)lround(x->temp));
    lv_label_set_text(wx_temp, buf);
    lv_label_set_text(wx_cond, weather_text(x->code));
    snprintf(buf, sizeof buf, "H %d\xC2\xB0  \xE2\x80\xA2  L %d\xC2\xB0", (int)lround(x->high), (int)lround(x->low));
    lv_label_set_text(wx_hilo, buf);
    snprintf(buf, sizeof buf, "%s  \xE2\x80\xA2  %d%% humidity", x->location, x->humidity);
    lv_label_set_text(wx_place, buf);
}

static void status_update(void)
{
    uint32_t bg = 0x1c2a22, dot = C_GOOD, fg = 0x7fd6a4;
    const char *text = m.controllers > 1 ? "Controllers online" : "Controller online";
    if (!m.reachable) { bg = 0x3a1d1f; dot = C_BAD; fg = 0xf2a3a3; text = "Can't reach ByteBeam"; }
    else if (!m.online) { bg = 0x3a2f17; dot = C_WARN; fg = 0xf3cf86; text = "Controller offline"; }
    lv_obj_set_style_bg_color(status_pill, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_color(status_dot, lv_color_hex(dot), 0);
    lv_obj_set_style_text_color(status_text, lv_color_hex(fg), 0);
    lv_label_set_text(status_text, text);
}

void home_clock(void)
{
    struct tm tm = local_tm((double)time(NULL));
    if (tm.tm_min == last_minute) return;                         /* redraw once a minute */
    last_minute = tm.tm_min;
    char buf[48];
    int h = tm.tm_hour % 12;
    snprintf(buf, sizeof buf, "%d:%02d", h ? h : 12, tm.tm_min);
    lv_label_set_text(lbl_time, buf);
    lv_label_set_text(lbl_ampm, tm.tm_hour < 12 ? "am" : "pm");
    lv_obj_align_to(lbl_ampm, lbl_time, LV_ALIGN_OUT_RIGHT_BOTTOM, 6, -9);
    strftime(buf, sizeof buf, "%A, %d %B", &tm);
    char *comma = strstr(buf, ", 0");
    if (comma) memmove(comma + 2, comma + 3, strlen(comma + 3) + 1);
    lv_label_set_text(lbl_date, buf);
    int hr = tm.tm_hour;
    lv_label_set_text(lbl_greet, hr >= 5 && hr < 12 ? "Good morning" : hr >= 12 && hr < 17 ? "Good afternoon"
                                 : hr >= 17 && hr < 22 ? "Good evening" : "Good night");
}

void home_update(void)
{
    weather_update();
    status_update();
    widgets_sync();
}

static void open_devices(lv_event_t *e)
{
    (void)e;
    show_page(true);
}

void home_create(lv_obj_t *root)
{
    lbl_time = label(root, &lv_font_montserrat_48, C_TEXT);
    lv_obj_set_pos(lbl_time, 18, 8);
    lbl_ampm = label(root, &lv_font_montserrat_20, C_MUTED);
    lbl_date = label(root, &lv_font_montserrat_16, 0xc9ccd1);
    lv_obj_set_pos(lbl_date, 21, 70);
    lbl_greet = label(root, &lv_font_montserrat_14, 0x8fb0ff);
    lv_obj_set_pos(lbl_greet, 21, 94);

    lv_obj_t *status_row = box(root, 18, 124, 240, 28, C_BG, 0);
    lv_obj_set_flex_flow(status_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(status_row, 8, 0);
    status_pill = box(status_row, 0, 0, LV_SIZE_CONTENT, 28, 0x1c2a22, LV_RADIUS_CIRCLE);
    lv_obj_set_style_pad_hor(status_pill, 11, 0);
    lv_obj_set_flex_flow(status_pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status_pill, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(status_pill, 7, 0);
    status_dot = box(status_pill, 0, 0, 8, 8, C_GOOD, LV_RADIUS_CIRCLE);
    status_text = label(status_pill, &lv_font_montserrat_12, 0x7fd6a4);

    lv_obj_t *dev_btn = box(status_row, 0, 0, LV_SIZE_CONTENT, 28, C_CARD, LV_RADIUS_CIRCLE);
    lv_obj_set_style_pad_hor(dev_btn, 12, 0);
    lv_obj_set_flex_flow(dev_btn, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(dev_btn, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(dev_btn, 6, 0);
    glyph(dev_btn, icon_s, 0xedba, 0xc9ccd1);
    lv_label_set_text(label(dev_btn, &lv_font_montserrat_12, 0xc9ccd1), "Devices");
    press_feedback(dev_btn, 80, 28);
    lv_obj_add_event_cb(dev_btn, open_devices, LV_EVENT_CLICKED, NULL);

    wx_card = box(root, 262, 14, 202, 138, C_CARD, 20);
    wx_icon = label(wx_card, icon_xl ? icon_xl : &lv_font_montserrat_28, 0xb9c2d0);
    lv_obj_set_pos(wx_icon, 14, 10);
    wx_temp = label(wx_card, &lv_font_montserrat_48, C_TEXT);
    lv_obj_align(wx_temp, LV_ALIGN_TOP_RIGHT, -14, 6);
    wx_cond = label(wx_card, &lv_font_montserrat_16, C_TEXT);
    lv_obj_set_pos(wx_cond, 16, 76);
    wx_hilo = label(wx_card, &lv_font_montserrat_12, 0xc9ccd1);
    lv_obj_set_pos(wx_hilo, 16, 98);
    wx_place = label(wx_card, &lv_font_montserrat_12, C_MUTED);
    lv_obj_set_pos(wx_place, 16, 116);
    lv_obj_set_width(wx_place, 202 - 30);
    lv_label_set_long_mode(wx_place, LV_LABEL_LONG_MODE_DOTS);
    wx_hint = label(wx_card, &lv_font_montserrat_14, C_MUTED);
    lv_obj_set_width(wx_hint, 202 - 32);
    lv_label_set_long_mode(wx_hint, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(wx_hint, "Set your city in the dashboard under Settings, Touchscreen.");
    lv_obj_center(wx_hint);

    row = box(root, PAD, ROW_Y, W - 2 * PAD, ROW_H, C_BG, 0);
    home_clock();
}
