/* Devices page: every device as a tile, tap to switch. Returns home by itself after inactivity. */
#include "ui_internal.h"

#include <stdio.h>
#include <string.h>

#define GAP 10
#define TILE_W ((W - 2 * PAD - GAP) / 2)
#define TILE_H 106
#define TOP 58

typedef struct {
    int id;
    lv_obj_t *tile, *iconbox, *icon, *sw, *spinner, *name, *sub;
} tile_t;

static lv_obj_t *grid, *summary;
static tile_t tiles[MAX_DEVICES];
static int tile_count = -1;

static void tile_clicked(lv_event_t *e)
{
    tile_t *t = lv_event_get_user_data(e);
    const device_t *d = device_by_id(t->id);
    if (can_switch(d)) data_request_switch(d->id, !d->on);
}

static void tile_build(tile_t *t, lv_obj_t *parent)
{
    lv_obj_t *o = t->tile = box(parent, 0, 0, TILE_W, TILE_H, C_CARD, 16);
    lv_obj_set_style_pad_all(o, 12, 0);
    press_feedback(o, TILE_W, TILE_H);
    lv_obj_add_event_cb(o, tile_clicked, LV_EVENT_CLICKED, t);

    t->iconbox = box(o, 0, 0, 34, 34, C_ICONBOX, 10);
    t->icon = glyph(t->iconbox, icon_m, 0xeb0d, C_MUTED);
    lv_obj_center(t->icon);

    t->sw = lv_switch_create(o);
    lv_obj_set_size(t->sw, 38, 22);
    lv_obj_align(t->sw, LV_ALIGN_TOP_RIGHT, 0, 6);
    lv_obj_set_clickable(t->sw, false);                         /* the whole tile is the button */
    lv_obj_set_style_bg_color(t->sw, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_color(t->sw, lv_color_hex(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(t->sw, lv_color_hex(0x8b9097), LV_PART_KNOB);
    lv_obj_set_style_bg_color(t->sw, lv_color_white(), LV_PART_KNOB | LV_STATE_CHECKED);
    lv_obj_set_style_pad_all(t->sw, -3, LV_PART_KNOB);

    t->spinner = lv_spinner_create(o);
    lv_spinner_set_anim_params(t->spinner, 900, 240);
    lv_obj_set_size(t->spinner, 22, 22);
    lv_obj_align(t->spinner, LV_ALIGN_TOP_RIGHT, -8, 6);
    lv_obj_set_style_arc_width(t->spinner, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_width(t->spinner, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(t->spinner, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_arc_color(t->spinner, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_clickable(t->spinner, false);
    lv_obj_set_hidden(t->spinner, true);

    t->name = label(o, &lv_font_montserrat_16, C_TEXT);
    lv_obj_set_width(t->name, TILE_W - 24);
    lv_label_set_long_mode(t->name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(t->name, LV_ALIGN_BOTTOM_LEFT, 0, -18);

    t->sub = label(o, &lv_font_montserrat_12, C_MUTED);
    lv_obj_set_width(t->sub, TILE_W - 24);
    lv_label_set_long_mode(t->sub, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(t->sub, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

static void tile_update(tile_t *t, const device_t *d)
{
    bool on = d->online && d->on;
    lv_obj_set_style_bg_color(t->tile, lv_color_hex(on ? C_CARD_ON : C_CARD), 0);
    lv_obj_set_style_bg_color(t->iconbox, lv_color_hex(on ? C_ICONBOX_ON : C_ICONBOX), 0);
    lv_obj_set_style_text_color(t->icon, lv_color_hex(on ? C_ICON_ON : C_MUTED), 0);
    lv_obj_set_style_opa(t->tile, d->online ? LV_OPA_COVER : LV_OPA_60, 0);
    lv_label_set_text(t->icon, icon_m ? utf8(icon_cp(d->icon)) : LV_SYMBOL_POWER);
    lv_label_set_text(t->name, d->name);

    if (on) lv_obj_add_state(t->sw, LV_STATE_CHECKED); else lv_obj_remove_state(t->sw, LV_STATE_CHECKED);
    lv_obj_set_hidden(t->sw, d->pending);
    lv_obj_set_hidden(t->spinner, !d->pending);

    char sub[64];
    if (d->pending) snprintf(sub, sizeof sub, "Checking...");
    else if (!d->online) snprintf(sub, sizeof sub, "Unavailable");
    else if (on && d->changed_at > 0 && time(NULL) - d->changed_at < 20 * 3600) {
        struct tm tm = local_tm(d->changed_at);
        char hhmm[16];
        fmt_clock(hhmm, sizeof hhmm, &tm);
        snprintf(sub, sizeof sub, "On since %s", hhmm);
    } else snprintf(sub, sizeof sub, on ? "On" : "Off");
    lv_label_set_text(t->sub, sub);
    lv_obj_set_style_text_color(t->sub, lv_color_hex(on ? C_MUTED_ON : C_MUTED), 0);
}

void devices_update(void)
{
    bool same = tile_count == m.count;
    for (int i = 0; same && i < m.count; i++) same = tiles[i].id == m.dev[i].id;
    if (!same) {                                                  /* devices added/removed: rebuild once */
        lv_obj_clean(grid);
        tile_count = m.count;
        for (int i = 0; i < m.count; i++) { tiles[i].id = m.dev[i].id; tile_build(&tiles[i], grid); }
    }
    int on = 0;
    for (int i = 0; i < m.count; i++) { tile_update(&tiles[i], &m.dev[i]); on += m.dev[i].online && m.dev[i].on; }
    char buf[32];
    snprintf(buf, sizeof buf, "%d of %d on", on, m.count);
    lv_label_set_text(summary, buf);
}

static void go_home(lv_event_t *e)
{
    (void)e;
    show_page(false);
}

void devices_create(lv_obj_t *root)
{
    lv_obj_t *back = box(root, 12, 10, LV_SIZE_CONTENT, 34, C_CARD, LV_RADIUS_CIRCLE);
    lv_obj_set_style_pad_hor(back, 12, 0);
    lv_obj_set_flex_flow(back, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(back, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(back, 6, 0);
    glyph(back, icon_s, 0xea19, C_TEXT);
    lv_label_set_text(label(back, &lv_font_montserrat_14, C_TEXT), "Home");
    press_feedback(back, 90, 34);
    lv_obj_add_event_cb(back, go_home, LV_EVENT_CLICKED, NULL);

    lv_obj_t *title = label(root, &lv_font_montserrat_20, C_TEXT);
    lv_label_set_text(title, "Devices");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 15);
    summary = label(root, &lv_font_montserrat_12, C_MUTED);
    lv_obj_align(summary, LV_ALIGN_TOP_RIGHT, -PAD, 20);

    grid = box(root, 0, TOP, W, H - TOP, C_BG, 0);
    lv_obj_set_style_pad_hor(grid, PAD, 0);
    lv_obj_set_style_pad_bottom(grid, PAD, 0);
    lv_obj_set_style_pad_row(grid, GAP, 0);
    lv_obj_set_style_pad_column(grid, GAP, 0);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_scrollable(grid, true);
    lv_obj_set_scroll_dir(grid, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(grid, LV_SCROLLBAR_MODE_ACTIVE);
}
