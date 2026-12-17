/* Full-screen takeover when a device switches, with one hand-made animation per device type.
 *
 * Built for the SPI panel: the background, name and state are drawn once; only a 160x160 canvas
 * (about 50 KB per frame instead of 300 KB) and a 4 px progress bar change, so the animation runs
 * at 20-30 fps on a 16 MHz link where a full-screen redraw manages about 6.
 */
#include "ui_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define CS 160                                    /* canvas size */
#define FRAME_MS 33
#define PI_F 3.14159265f

typedef void (*anim_fn)(float t, bool on);
typedef struct { const char *icon, *title; uint32_t accent; anim_fn fn; } anim_t;
typedef struct { char name[48], room[48], icon[24]; bool on; int seconds; } item_t;

static lv_obj_t *root, *canvas, *lbl_name, *lbl_state, *lbl_meta, *bar;
static lv_draw_buf_t *buf;
static lv_timer_t *timer;
static lv_layer_t layer;
static lv_color_t ACC, BG, DIM;
static const anim_t *cur;
static bool cur_on;
static uint32_t started, dur_ms, frames;
static item_t queue[4];
static int qn;

/* ---------- drawing helpers (canvas coordinates, centre 80,80) ---------- */

static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static float ease_out(float u) { u = clamp01(u); return 1 - (1 - u) * (1 - u) * (1 - u); }
static float ease_in_out(float u) { u = clamp01(u); return u < .5f ? 4 * u * u * u : 1 - powf(-2 * u + 2, 3) / 2; }
static float back_out(float u) { u = clamp01(u); float c = 1.7f; return 1 + (c + 1) * powf(u - 1, 3) + c * powf(u - 1, 2); }
static lv_opa_t opa(float x) { return (lv_opa_t)(255 * clamp01(x)); }
static lv_color_t mix(lv_color_t a, lv_color_t b, float k) { return lv_color_mix(a, b, (uint8_t)(255 * clamp01(k))); }
static lv_color_t hex(uint32_t c) { return lv_color_hex(c); }

static void ln(float x1, float y1, float x2, float y2, int w, lv_color_t c, lv_opa_t o)
{
    if (!o) return;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.p1.x = x1; d.p1.y = y1; d.p2.x = x2; d.p2.y = y2;
    d.width = w; d.color = c; d.opa = o; d.round_start = 1; d.round_end = 1;
    lv_draw_line(&layer, &d);
}

static void arc(float cx, float cy, float r, float a0, float a1, int w, lv_color_t c, lv_opa_t o)
{
    if (!o || r < 1 || a1 - a0 < 0.5f) return;
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.center.x = (int32_t)cx; d.center.y = (int32_t)cy; d.radius = (uint16_t)r;
    a0 = fmodf(a0, 360); if (a0 < 0) a0 += 360;
    a1 = fmodf(a1, 360); if (a1 < 0) a1 += 360;
    d.start_angle = a0; d.end_angle = a1;
    d.width = w; d.color = c; d.opa = o; d.rounded = 1;
    lv_draw_arc(&layer, &d);
}

static void tri(float x0, float y0, float x1, float y1, float x2, float y2, lv_color_t c, lv_opa_t o)
{
    if (!o) return;
    lv_draw_triangle_dsc_t d;
    lv_draw_triangle_dsc_init(&d);
    d.p[0].x = x0; d.p[0].y = y0; d.p[1].x = x1; d.p[1].y = y1; d.p[2].x = x2; d.p[2].y = y2;
    d.color = c; d.opa = o;
    lv_draw_triangle(&layer, &d);
}

static void rect(float x, float y, float w, float h, int r, lv_color_t c, lv_opa_t o)
{
    if (!o || w < 1 || h < 1) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = r; d.bg_color = c; d.bg_opa = o;
    lv_area_t a = { (int32_t)x, (int32_t)y, (int32_t)(x + w - 1), (int32_t)(y + h - 1) };
    lv_draw_rect(&layer, &d, &a);
}

static void frame(float x, float y, float w, float h, int r, int bw, lv_color_t c, lv_opa_t o)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = r; d.bg_opa = LV_OPA_TRANSP;
    d.border_width = bw; d.border_color = c; d.border_opa = o;
    lv_area_t a = { (int32_t)x, (int32_t)y, (int32_t)(x + w - 1), (int32_t)(y + h - 1) };
    lv_draw_rect(&layer, &d, &a);
}

static void dot(float cx, float cy, float r, lv_color_t c, lv_opa_t o)
{
    rect(cx - r, cy - r, 2 * r, 2 * r, LV_RADIUS_CIRCLE, c, o);
}

static void polar(float cx, float cy, float deg, float r, float *x, float *y)
{
    float a = deg * PI_F / 180;
    *x = cx + cosf(a) * r;
    *y = cy + sinf(a) * r;
}

/* ---------- the animations ---------- */

/* Fan: blades spin up with real inertia (speed eases in, angle is its integral) and leave
   motion trails at speed; switching off coasts to a stop. */
static void anim_fan(float t, bool on)
{
    const float T = on ? 1.4f : 2.4f, w = 900;          /* seconds to full speed / to stop, deg/s */
    float u = clamp01(t / T), ang, speed;
    if (on) {
        speed = t < T ? 1 - powf(1 - u, 3) : 1;
        ang = t < T ? w * T * (u - (1 - powf(1 - u, 4)) / 4) : w * T * .75f + w * (t - T);
    } else {
        speed = powf(1 - u, 3);
        ang = w * T * (1 - powf(1 - u, 4)) / 4;
    }
    lv_color_t blade = mix(ACC, DIM, on ? .35f + .65f * speed : .25f + .75f * speed);
    frame(8, 8, 144, 144, LV_RADIUS_CIRCLE, 3, mix(ACC, BG, .35f), 255);
    for (int s = 0; s < 8; s++) {                        /* guard spokes */
        float x1, y1, x2, y2;
        polar(80, 80, s * 45 + 22.5f, 22, &x1, &y1);
        polar(80, 80, s * 45 + 22.5f, 70, &x2, &y2);
        ln(x1, y1, x2, y2, 1, ACC, 40);
    }
    for (int k = 0; k < 3; k++) {
        float base = ang + k * 120;
        for (int r = 0; r < 3 && speed > .2f; r++)          /* motion blur behind each blade */
            arc(80, 80, 30 + r * 10, base - 20 - 80 * speed, base - 20, 6, ACC, opa(.22f * speed * (1 - r * .25f)));
        float x0, y0, x1, y1, x2, y2, xt, yt;
        polar(80, 80, base, 14, &x0, &y0);
        polar(80, 80, base - 24, 50, &x1, &y1);
        polar(80, 80, base + 12, 54, &x2, &y2);
        tri(x0, y0, x1, y1, x2, y2, blade, 255);              /* paddle: narrow root, wide tip */
        polar(80, 80, base - 6, 48, &xt, &yt);
        dot(xt, yt, 15, blade, 255);
    }
    dot(80, 80, 15, mix(ACC, BG, .25f), 255);
    dot(80, 80, 6, BG, 255);
}

/* Bulb: the filament warms, the glass fills with light, then rays reach out and breathe. */
static void anim_bulb(float t, bool on)
{
    float g = on ? ease_out(t / .7f) : 1 - ease_out(t / .9f);           /* glow */
    float r = on ? ease_out((t - .35f) / .6f) : 1 - ease_out(t / .4f);  /* rays */
    float breathe = on ? sinf(t * 3.2f) : 0;
    if (r > 0) {
        dot(80, 66, 54 + 3 * breathe, ACC, opa(.10f * r));
        for (int i = 0; i < 7; i++) {
            float a = 150 + i * 40, x1, y1, x2, y2;
            polar(80, 66, a, 46, &x1, &y1);
            polar(80, 66, a, 46 + r * (16 + 3 * breathe), &x2, &y2);
            ln(x1, y1, x2, y2, 5, ACC, opa(r));
        }
    }
    dot(80, 66, 33, mix(ACC, BG, .15f + .85f * g), 255);
    frame(47, 33, 66, 66, LV_RADIUS_CIRCLE, 4, mix(ACC, DIM, .3f + .7f * g), 255);
    lv_color_t fil = mix(hex(0xffffff), DIM, g);
    ln(70, 78, 75, 68, 3, fil, 255); ln(75, 68, 80, 78, 3, fil, 255);
    ln(80, 78, 85, 68, 3, fil, 255); ln(85, 68, 90, 78, 3, fil, 255);
    rect(66, 99, 28, 8, 3, DIM, 255);
    rect(68, 109, 24, 6, 3, DIM, 255);
    rect(73, 117, 14, 6, 3, DIM, 255);
}

/* Desk lamp: a quick warm-up flicker, then a cone of light pours down onto the desk. */
static void anim_desk_lamp(float t, bool on)
{
    float g;
    if (on) g = t < .12f ? .7f : t < .22f ? .15f : t < .3f ? .5f : ease_out((t - .3f) / .5f);
    else g = 1 - ease_in_out(t / .7f);
    float reach = on ? 1 : .25f + .75f * g;
    tri(112, 74, 132, 64, 60 + 50 * (1 - reach), 150, ACC, opa(.38f * g));
    tri(132, 64, 158, 150, 60 + 50 * (1 - reach), 150, ACC, opa(.38f * g));
    rect(46, 144, 112, 8, 4, ACC, opa(.5f * g));                      /* pool of light */
    rect(20, 150, 132, 3, 1, DIM, 160);                                /* desk */
    rect(28, 140, 50, 9, 4, DIM, 255);                                 /* base */
    ln(50, 140, 42, 96, 6, DIM, 255);
    ln(42, 96, 92, 56, 6, DIM, 255);
    dot(42, 96, 6, DIM, 255);
    tri(88, 44, 134, 56, 108, 84, mix(ACC, DIM, .35f + .4f * g), 255); /* shade */
    dot(121, 70, 6, mix(hex(0xfff4d6), DIM, g), 255);                  /* bulb in the shade */
}

/* Floor lamp: the shade lights up and throws soft light up the wall and down the pole. */
static void anim_floor_lamp(float t, bool on)
{
    float g = on ? ease_out(t / .9f) * (.92f + .08f * sinf(t * 2.4f)) : 1 - ease_out(t / .9f);
    for (int r = 0; r < 4; r++) dot(80, 50, 26 + r * 12, ACC, opa(.09f * g));
    tri(60, 66, 100, 66, 112, 146, ACC, opa(.14f * g));       /* light spilling down */
    tri(60, 66, 48, 146, 112, 146, ACC, opa(.14f * g));
    rect(36, 144, 88, 10, 5, ACC, opa(.3f * g));
    ln(80, 66, 80, 146, 5, DIM, 255);
    rect(56, 146, 48, 7, 3, DIM, 255);
    lv_color_t shade = mix(ACC, DIM, .3f + .7f * g);
    tri(56, 66, 104, 66, 94, 34, shade, 255);
    tri(56, 66, 94, 34, 66, 34, shade, 255);
}

/* TV: an old CRT switching on (dot, line, picture, colour bars and a rolling scanline);
   switching off collapses to a line, then a fading dot. */
static void anim_tv(float t, bool on)
{
    const float sx = 26, sy = 38, sw = 108, sh = 70, cx = 80, cy = 73;
    rect(sx - 2, sy - 2, sw + 4, sh + 4, 6, hex(0x05060a), 255);
    float wf, hf, bars, dotr = 0;
    if (on) {
        dotr = t < .18f ? 2 + 10 * t : 0;
        wf = t < .18f ? 0 : ease_out((t - .18f) / .22f);
        hf = t < .4f ? 0 : ease_out((t - .4f) / .3f);
        bars = clamp01((t - .7f) / .4f);
    } else {
        hf = 1 - ease_in_out(t / .25f);
        wf = t < .25f ? 1 : 1 - ease_in_out((t - .25f) / .2f);
        bars = 1 - clamp01(t / .15f);
        dotr = t >= .45f ? 4 * (1 - clamp01((t - .45f) / .35f)) : 0;
    }
    if (wf > 0) {
        float w = 4 + (sw - 4) * wf, h = 2 + (sh - 2) * hf;
        rect(cx - w / 2, cy - h / 2, w, h, 2, mix(hex(0xffffff), ACC, 1 - .3f * bars), 255);
        if (bars > 0 && hf > .95f) {
            static const uint32_t col[7] = {0xe9e9e9, 0xe6d84a, 0x4ad6e0, 0x5ad35a, 0xd257cf, 0xd64a4a, 0x4a5ad6};
            float bw = sw / 7;
            for (int i = 0; i < 7; i++) rect(sx + i * bw, sy, bw + 1, sh, 0, hex(col[i]), opa(bars));
            if (on) rect(sx, sy + fmodf(t * 70, sh - 6), sw, 6, 0, hex(0xffffff), opa(.18f * bars));
        }
    }
    if (dotr > 0) dot(cx, cy, dotr, hex(0xffffff), 255);
    frame(18, 30, 124, 86, 9, 6, DIM, 255);
    ln(80, 118, 80, 126, 4, DIM, 255);
    ln(58, 128, 102, 128, 5, DIM, 255);
}

/* Computer: the screen lights, then windows pop in one by one with a bit of bounce and a
   blinking cursor; switching off folds the windows away. */
static void anim_monitor(float t, bool on)
{
    const float sx = 22, sy = 32, sw = 116, sh = 72;
    float lit = on ? ease_out(t / .35f) : 1 - ease_out((t - .55f) / .3f);
    rect(sx, sy, sw, sh, 4, mix(hex(0x1b2f63), hex(0x05060a), lit), 255);
    static const float win[3][4] = {{30, 40, 58, 36}, {68, 50, 62, 42}, {40, 76, 50, 22}};
    for (int i = 0; i < 3; i++) {
        float s = on ? back_out((t - .35f - i * .22f) / .35f) : 1 - ease_in_out((t - (2 - i) * .14f) / .3f);
        if (s <= 0) continue;
        float w = win[i][2] * s, h = win[i][3] * s, x = win[i][0] + (win[i][2] - w) / 2, y = win[i][1] + (win[i][3] - h) / 2;
        if (!on) { x += (80 - x - w / 2) * (1 - s); y += (100 - y - h / 2) * (1 - s); }
        rect(x, y, w, h, 3, hex(0xe8edf7), opa(lit));
        rect(x, y, w, h * .22f, 3, ACC, opa(lit));
    }
    if (on && t > 1.2f && fmodf(t, .9f) < .45f) rect(112, 92, 2, 9, 0, hex(0xffffff), 255);
    frame(14, 24, 132, 88, 8, 6, DIM, 255);
    tri(70, 112, 90, 112, 94, 126, DIM, 255);
    tri(70, 112, 94, 126, 66, 126, DIM, 255);
    rect(52, 126, 56, 6, 3, DIM, 255);
}

/* Plug: the plug slides into the socket with a little overshoot, sparks on contact, then
   energy flows along the cable. Switching off pulls it back out. */
static void anim_plug(float t, bool on)
{
    float k = on ? back_out(t / .7f) : 1 - ease_in_out(t / .6f);
    float px = 6 + 40 * k;                                    /* plug body x; prongs touch at 46 */
    bool live = on && t > .65f;
    rect(98, 44, 54, 72, 14, mix(ACC, DIM, live ? .55f : .15f), 255);
    rect(104, 50, 42, 60, 11, BG, 255);
    rect(114, 70, 5, 14, 2, DIM, 255);
    rect(131, 70, 5, 14, 2, DIM, 255);
    ln(0, 80, px, 80, 6, DIM, 255);                           /* cable */
    if (live)
        for (int i = 0; i < 4; i++) dot(fmodf(t * 90 + i * 24, px > 8 ? px : 8), 80, 3, ACC, 220);
    rect(px, 58, 44, 44, 9, mix(ACC, DIM, live ? .6f : .2f), 255);
    rect(px + 44, 68, 16, 5, 2, DIM, 255);                    /* prongs */
    rect(px + 44, 87, 16, 5, 2, DIM, 255);
    if (on && t > .6f && t < 1.15f) {
        float s = clamp01((t - .6f) / .55f);
        for (int i = 0; i < 8; i++) {
            float x1, y1, x2, y2;
            polar(106, 80, i * 45, 10 + 18 * s, &x1, &y1);
            polar(106, 80, i * 45, 16 + 26 * s, &x2, &y2);
            ln(x1, y1, x2, y2, 3, hex(0xffffff), opa(1 - s));
        }
    }
    if (live) {                                               /* bolt above the socket */
        float p = .7f + .3f * sinf(t * 5);
        tri(126, 14, 116, 32, 124, 30, ACC, opa(p));
        tri(124, 30, 132, 26, 120, 44, ACC, opa(p));
    }
}

/* Speaker: sound ripples out in rings, each fading as it grows; switching off shrinks them
   to silence and draws a mute cross. */
static void anim_speaker(float t, bool on)
{
    float g = on ? clamp01(t / .3f) : 1 - clamp01(t / .7f);
    for (int k = 0; k < 3; k++) {
        float ph = on ? fmodf(t * .9f + k / 3.f, 1) : clamp01(1 - t / .7f) * (k + 1) / 3.f;
        arc(60, 80, 22 + ph * 72, 310, 410, 7, ACC, opa(g * (1 - ph) * 1.3f));
    }
    rect(24, 64, 20, 32, 4, mix(ACC, DIM, .3f), 255);
    tri(42, 66, 66, 42, 66, 118, mix(ACC, DIM, .3f), 255);
    tri(42, 66, 66, 118, 42, 94, mix(ACC, DIM, .3f), 255);
    if (!on) {
        float x = ease_out((t - .6f) / .3f);
        ln(100, 66, 100 + 24 * x, 66 + 24 * x, 5, DIM, opa(x * 3));
        ln(124, 66, 124 - 24 * x, 66 + 24 * x, 5, DIM, opa(x * 3));
    }
}

/* Coffee: three wisps of steam curl up from the cup and drift; switching off they thin out. */
static void anim_coffee(float t, bool on)
{
    float g = on ? ease_out(t / 1.0f) : 1 - ease_out(t / 1.4f);
    for (int k = 0; k < 3; k++) {
        float bx = 62 + k * 16, px = bx, py = 86;
        for (int j = 1; j <= 12; j++) {
            float y = 86 - j * 6.f;
            float x = bx + sinf((y + t * 45) * .11f + k * 2.1f) * 6 * (j / 12.f) * (.5f + .5f * g);
            ln(px, py, x, y, 5, hex(0xeee6dc), opa(g * (1 - j / 13.f)));
            px = x; py = y;
        }
    }
    rect(36, 138, 92, 7, 4, DIM, 255);                        /* saucer */
    rect(46, 92, 64, 48, 12, mix(ACC, DIM, .45f), 255);
    rect(52, 92, 52, 8, 4, hex(0x3b2414), 255);               /* coffee */
    arc(110, 113, 13, 270, 450, 6, mix(ACC, DIM, .45f), 255);  /* handle */
}

/* Snowflake (AC): the flake draws itself branch by branch, turns slowly and frost falls;
   switching off it melts into a drop. */
static void anim_snowflake(float t, bool on)
{
    float rot = on && t > .9f ? (t - .9f) * 22 : 0;
    for (int b = 0; b < 6; b++) {
        float grow = on ? ease_out((t - b * .07f) / .55f) : 1 - ease_in_out((t - b * .04f) / .55f);
        if (grow <= 0) continue;
        float a = b * 60 + rot - 90, L = 54 * grow, x, y;
        polar(80, 76, a, L, &x, &y);
        ln(80, 76, x, y, 5, ACC, 255);
        for (int s = 0; s < 2; s++) {
            float at = L * (s ? .78f : .5f), tw = 11 * grow * (s ? .7f : 1), bx, by, ex, ey;
            polar(80, 76, a, at, &bx, &by);
            polar(bx, by, a + 45, tw, &ex, &ey); ln(bx, by, ex, ey, 4, ACC, 255);
            polar(bx, by, a - 45, tw, &ex, &ey); ln(bx, by, ex, ey, 4, ACC, 255);
        }
    }
    dot(80, 76, 7, ACC, on ? 255 : opa(1 - (t - .3f) / .3f));
    if (on) {
        for (int i = 0; i < 9; i++) {
            float x = fmodf(i * 37.f + 11, 150) + 5, y = fmodf(i * 53.f + t * (28 + i * 3), 168) - 4;
            dot(x, y, 2 + (i % 3), hex(0xdff3ff), opa(clamp01((t - .6f) / .6f) * .8f));
        }
    } else {
        float d = clamp01((t - .45f) / .6f);
        dot(80, 76 + 60 * d * d, 5 + 2 * d, ACC, opa(d * 2 * (1 - d)));
        float pw = ease_out((d - .8f) / .4f);
        rect(80 - 26 * pw, 140, 52 * pw, 6, 3, mix(ACC, DIM, .5f), 255);
    }
}

/* Night light: the crescent rises in, then stars twinkle at their own pace; off, the stars
   go out first and the moon settles away. */
static void anim_moon(float t, bool on)
{
    float g = on ? ease_out(t / .8f) : 1 - ease_out((t - .3f) / .7f);
    float y = on ? 70 + 18 * (1 - g) : 70;
    dot(70, y, 36, on ? ACC : mix(ACC, DIM, g), on ? opa(g) : 255);
    dot(88, y - 12, 32, BG, 255);
    static const float st[5][3] = {{118, 36, 0}, {130, 82, 1.7f}, {104, 118, 3.1f}, {30, 34, 4.4f}, {136, 128, 5.6f}};
    for (int i = 0; i < 5; i++) {
        float appear = on ? ease_out((t - .5f - i * .15f) / .4f) : 1 - ease_out(t / .4f);
        float s = appear * (4 + 3 * sinf(t * 3 + st[i][2]));
        if (s <= .5f) continue;
        ln(st[i][0] - s, st[i][1], st[i][0] + s, st[i][1], 3, hex(0xffffff), 230);
        ln(st[i][0], st[i][1] - s, st[i][0], st[i][1] + s, 3, hex(0xffffff), 230);
    }
}

/* Anything else: the power symbol draws itself, then pulses gently. */
static void anim_power(float t, bool on)
{
    float p = on ? ease_out(t / .9f) : 1 - ease_in_out(t / .8f);
    float l = on ? ease_out((t - .5f) / .4f) : 1 - ease_in_out(t / .5f);
    float pulse = on && t > 1.3f ? .5f + .5f * sinf((t - 1.3f) * 3) : 0;
    if (pulse > 0) frame(22, 26, 116, 116, LV_RADIUS_CIRCLE, 3, ACC, opa(.25f * pulse));
    if (!on) { arc(80, 84, 46, 300, 600, 11, DIM, 255); ln(80, 34, 80, 76, 11, DIM, 255); }
    arc(80, 84, 46, 300, 300 + 300 * p, 11, mix(ACC, DIM, .2f + .8f * p), 255);
    if (l > 0) ln(80, 34, 80, 34 + 42 * l, 11, mix(ACC, DIM, .2f + .8f * l), 255);
}

static const anim_t ANIMS[] = {
    {"fan", "Fan", 0x4fd1c5, anim_fan},
    {"lightbulb", "Bulb", 0xffc94d, anim_bulb},
    {"lamp-desk", "Desk lamp", 0xffb347, anim_desk_lamp},
    {"lamp-floor", "Floor lamp", 0xffcf7a, anim_floor_lamp},
    {"tv", "TV", 0x7aa2ff, anim_tv},
    {"monitor", "Computer", 0x8ab4ff, anim_monitor},
    {"plug", "Plug", 0x6ee7a8, anim_plug},
    {"speaker", "Speaker", 0xc084fc, anim_speaker},
    {"coffee", "Coffee maker", 0xd6a26a, anim_coffee},
    {"snowflake", "Air conditioner", 0x7dd3fc, anim_snowflake},
    {"moon-star", "Night light", 0xc4b5fd, anim_moon},
    {"power", "Power", 0x4d7cf5, anim_power},
};

static const anim_t *anim_for(const char *icon)
{
    for (size_t i = 0; i < sizeof ANIMS / sizeof ANIMS[0]; i++) if (strcmp(ANIMS[i].icon, icon) == 0) return &ANIMS[i];
    return &ANIMS[sizeof ANIMS / sizeof ANIMS[0] - 1];
}

/* ---------- engine ---------- */

static void draw_frame(float t)
{
    lv_canvas_fill_bg(canvas, BG, LV_OPA_COVER);
    lv_canvas_init_layer(canvas, &layer);
    cur->fn(t, cur_on);
    lv_canvas_finish_layer(canvas, &layer);
}

static void start(const item_t *it)
{
    cur = anim_for(it->icon);
    cur_on = it->on;
    ACC = hex(cur->accent);
    DIM = hex(it->on ? 0x5b6270 : 0x464c57);
    BG = it->on ? lv_color_mix(ACC, hex(C_BG), 30) : hex(0x101216);   /* a hint of the device's colour */
    dur_ms = (uint32_t)it->seconds * 1000;
    started = lv_tick_get();

    lv_obj_set_style_bg_color(root, BG, 0);
    lv_label_set_text(lbl_name, it->name);
    lv_label_set_text(lbl_state, it->on ? "On" : "Off");
    lv_obj_set_style_text_color(lbl_state, it->on ? ACC : hex(C_MUTED), 0);
    struct tm tm = local_tm((double)time(NULL));
    char hhmm[16], meta[96];
    fmt_clock(hhmm, sizeof hhmm, &tm);
    snprintf(meta, sizeof meta, it->room[0] ? "%s  \xE2\x80\xA2  %s" : "%s%s", it->room, hhmm);
    lv_label_set_text(lbl_meta, meta);
    lv_obj_set_style_bg_color(bar, it->on ? ACC : hex(C_MUTED), 0);
    lv_obj_set_width(bar, W);
    draw_frame(0);
    frames = 1;
    lv_obj_set_hidden(root, false);
    lv_obj_move_foreground(root);
    lv_timer_resume(timer);
}

static void finish(void)
{
    uint32_t el = lv_tick_elaps(started);
    printf("takeover %s %s: %u frames in %u ms (%.1f fps)\n", cur->icon, cur_on ? "on" : "off",
           (unsigned)frames, (unsigned)el, el ? frames * 1000.0 / el : 0.0);
    fflush(stdout);
    if (qn > 0) {
        item_t next = queue[0];
        memmove(queue, queue + 1, sizeof queue[0] * (size_t)--qn);
        start(&next);
        return;
    }
    lv_timer_pause(timer);
    lv_obj_set_hidden(root, true);
    cur = NULL;
}

static void tick(lv_timer_t *t)
{
    (void)t;
    if (!cur) return;
    uint32_t el = lv_tick_elaps(started);
    if (el >= dur_ms) { finish(); return; }
    draw_frame(el / 1000.f);
    frames++;
    lv_obj_set_width(bar, (int32_t)(W * (1 - (float)el / dur_ms)));
}

static void dismiss(lv_event_t *e)
{
    (void)e;
    qn = 0;
    finish();
}

bool takeover_active(void) { return cur != NULL; }

void takeover_show(const device_t *d, bool on, int seconds)
{
    item_t it;
    snprintf(it.name, sizeof it.name, "%s", d->name);
    snprintf(it.room, sizeof it.room, "%s", d->room);
    snprintf(it.icon, sizeof it.icon, "%s", d->icon);
    it.on = on;
    it.seconds = seconds < 2 ? 2 : seconds;
    if (!cur) { start(&it); return; }
    if (qn < (int)(sizeof queue / sizeof queue[0])) {
        it.seconds = it.seconds > 3 ? 3 : it.seconds;         /* several at once ("all off"): keep it brisk */
        queue[qn++] = it;
    }
}

void takeover_showcase(const char *which, int seconds)
{
    static device_t demo;
    for (size_t i = 0; i < sizeof ANIMS / sizeof ANIMS[0]; i++) {
        if (strcmp(which, "all") != 0 && strcmp(which, ANIMS[i].icon) != 0) continue;
        snprintf(demo.icon, sizeof demo.icon, "%s", ANIMS[i].icon);
        snprintf(demo.name, sizeof demo.name, "%s", ANIMS[i].title);
        snprintf(demo.room, sizeof demo.room, "Preview");
        for (int on = 1; on >= 0; on--) {
            if (!cur) takeover_show(&demo, on, seconds);
            else if (qn < (int)(sizeof queue / sizeof queue[0])) {
                item_t it = {0};
                snprintf(it.name, sizeof it.name, "%s", demo.name);
                snprintf(it.room, sizeof it.room, "%s", demo.room);
                snprintf(it.icon, sizeof it.icon, "%s", demo.icon);
                it.on = on;
                it.seconds = seconds;
                queue[qn++] = it;
            }
        }
    }
}

void takeover_create(lv_obj_t *parent)
{
    root = box(parent, 0, 0, W, H, 0x101216, 0);
    lv_obj_set_clickable(root, true);
    lv_obj_add_event_cb(root, dismiss, LV_EVENT_CLICKED, NULL);

    buf = lv_draw_buf_create(CS, CS, LV_COLOR_FORMAT_RGB565, 0);
    canvas = lv_canvas_create(root);
    lv_canvas_set_draw_buf(canvas, buf);
    lv_obj_set_pos(canvas, 36, (H - CS) / 2);

    lbl_name = label(root, &lv_font_montserrat_28, C_TEXT);
    lv_obj_set_pos(lbl_name, 222, 92);
    lv_obj_set_width(lbl_name, W - 222 - PAD);
    lv_label_set_long_mode(lbl_name, LV_LABEL_LONG_MODE_DOTS);
    lbl_state = label(root, &lv_font_montserrat_48, C_TEXT);
    lv_obj_set_pos(lbl_state, 220, 128);
    lbl_meta = label(root, &lv_font_montserrat_14, C_MUTED);
    lv_obj_set_pos(lbl_meta, 223, 190);
    bar = box(root, 0, H - 4, W, 4, C_ACCENT, 0);

    timer = lv_timer_create(tick, FRAME_MS, NULL);
    lv_timer_pause(timer);
    lv_obj_set_hidden(root, true);
}
