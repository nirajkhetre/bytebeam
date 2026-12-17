/* bytebeam-screen: native touchscreen UI for ByteBeam (LVGL).
 *
 *   bytebeam-screen [--demo] [--gateway HOST:PORT] [--sleep SECONDS] [--icons FILE]
 *                   [--snapshot FILE.bmp] [--test-switch ID:0|1]
 * Preview:          [--showcase all|fan|lightbulb|...] [--spi-sim MHZ] [--frames DIR] [--page devices]
 * Pi only:          [--fb /dev/fb1] [--touch /dev/input/event0] [--rotate 0|90|180|270]
 *                   [--calibrate X0,Y0,X1,Y1] [--swap-xy]
 */
#include "data.h"
#include "ui.h"
#include "lvgl.h"

#include <stdbool.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
  #include <windows.h>
  static void sleep_ms(uint32_t ms) { Sleep(ms); }
  static uint32_t millis(void) { return (uint32_t)GetTickCount64(); }
#else
  #include <unistd.h>
  static void sleep_ms(uint32_t ms) { usleep(ms * 1000); }
  static uint32_t millis(void)
  {
      struct timespec ts;
      clock_gettime(CLOCK_MONOTONIC, &ts);
      return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
  }
#endif

#ifndef ICON_FONT_DEFAULT
#define ICON_FONT_DEFAULT "tabler-icons.ttf"
#endif

/* Preview the real panel's speed: every flushed pixel costs 16 bits on an SPI link of MHZ. */
static void spi_sim(lv_event_t *e)
{
    const lv_area_t *a = lv_event_get_param(e);
    float mhz = *(float *)lv_event_get_user_data(e);
    double us = (double)lv_area_get_size(a) * 16.0 / mhz;
    if (us >= 1000) sleep_ms((uint32_t)(us / 1000));
}

static int write_bmp(const char *path, lv_draw_buf_t *buf)
{
    int w = buf->header.w, h = buf->header.h, row = (w * 3 + 3) & ~3;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    uint32_t size = 54 + (uint32_t)row * h;
    uint8_t hdr[54] = {'B', 'M'};
    memcpy(hdr + 2, &size, 4);
    hdr[10] = 54; hdr[14] = 40;
    memcpy(hdr + 18, &w, 4);
    memcpy(hdr + 22, &h, 4);
    hdr[26] = 1; hdr[28] = 24;
    fwrite(hdr, 1, 54, f);
    uint8_t *line = calloc(1, (size_t)row);
    for (int y = h - 1; y >= 0; y--) {                       /* BMP rows go bottom-up */
        const uint16_t *src = (const uint16_t *)(buf->data + (size_t)y * buf->header.stride);
        for (int x = 0; x < w; x++) {
            uint16_t p = src[x];
            line[x * 3 + 0] = (uint8_t)((p & 0x1F) << 3);
            line[x * 3 + 1] = (uint8_t)(((p >> 5) & 0x3F) << 2);
            line[x * 3 + 2] = (uint8_t)((p >> 11) << 3);
        }
        fwrite(line, 1, (size_t)row, f);
    }
    free(line);
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    bool demo = false;
    char host[128] = "127.0.0.1", port[16] = "8000";
    const char *snapshot = NULL, *icons = ICON_FONT_DEFAULT, *showcase = NULL, *frames_dir = NULL;
    static float spi_mhz = 0;
    bool devices_page = false;
    int sleep_s = 60, test_id = -1, test_on = 0;
#ifndef BYTEBEAM_SIM
    const char *fb = "/dev/fb1", *touch = "/dev/input/event0";
    int rotate = 90, cal[4] = {0}, have_cal = 0, swap_xy = 0;
#endif

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--demo")) demo = true;
        else if (!strcmp(a, "--gateway") && v) { sscanf(v, "%127[^:]:%15s", host, port); i++; }
        else if (!strcmp(a, "--sleep") && v) { sleep_s = atoi(v); i++; }
        else if (!strcmp(a, "--icons") && v) { icons = v; i++; }
        else if (!strcmp(a, "--snapshot") && v) { snapshot = v; sleep_s = 0; i++; }
        else if (!strcmp(a, "--test-switch") && v) { sscanf(v, "%d:%d", &test_id, &test_on); i++; }
        else if (!strcmp(a, "--showcase") && v) { showcase = v; i++; }
        else if (!strcmp(a, "--page") && v) { devices_page = !strcmp(v, "devices"); i++; }
        else if (!strcmp(a, "--spi-sim") && v) { spi_mhz = (float)atof(v); i++; }
        else if (!strcmp(a, "--frames") && v) { frames_dir = v; i++; }
#ifndef BYTEBEAM_SIM
        else if (!strcmp(a, "--fb") && v) { fb = v; i++; }
        else if (!strcmp(a, "--touch") && v) { touch = v; i++; }
        else if (!strcmp(a, "--rotate") && v) { rotate = atoi(v); i++; }
        else if (!strcmp(a, "--calibrate") && v) { have_cal = sscanf(v, "%d,%d,%d,%d", &cal[0], &cal[1], &cal[2], &cal[3]) == 4; i++; }
        else if (!strcmp(a, "--swap-xy")) swap_xy = 1;
#endif
        else { fprintf(stderr, "Unknown option %s (see the top of src/main.c)\n", a); return 2; }
    }

    lv_init();
    lv_tick_set_cb(millis);

#ifdef BYTEBEAM_SIM
    lv_sdl_window_create(480, 320);
    lv_sdl_mouse_create();
#else
    lv_display_t *disp = lv_linux_fbdev_create();
    lv_linux_fbdev_set_file(disp, fb);
    lv_display_set_rotation(disp, rotate == 90 ? LV_DISPLAY_ROTATION_90 : rotate == 180 ? LV_DISPLAY_ROTATION_180
                                : rotate == 270 ? LV_DISPLAY_ROTATION_270 : LV_DISPLAY_ROTATION_0);
    lv_indev_t *ts = lv_evdev_create(LV_INDEV_TYPE_POINTER, touch);
    if (!ts) fprintf(stderr, "No touch input at %s; the screen will only display\n", touch);
    if (ts && have_cal) lv_evdev_set_calibration(ts, cal[0], cal[1], cal[2], cal[3]);
    if (ts && swap_xy) lv_evdev_set_swap_axes(ts, true);
#endif

    if (spi_mhz > 0) lv_display_add_event_cb(lv_display_get_default(), spi_sim, LV_EVENT_FLUSH_START, &spi_mhz);
    data_start(host, port, demo);
    ui_create(icons, sleep_s);
    if (devices_page) ui_show_devices();
    bool showcase_started = false;
    uint32_t next_frame = 0;
    int frame_no = 0;

    uint32_t started = millis(), snap_after = test_id >= 0 ? 5000 : 2500;
    for (;;) {
        uint32_t wait = lv_timer_handler();
        if (showcase && !showcase_started && millis() - started > 1200) {
            takeover_showcase(showcase, 4);
            showcase_started = true;
        }
        if (frames_dir && showcase_started && millis() >= next_frame) {   /* frames for GIFs */
            next_frame = millis() + 50;
            if (!takeover_active()) return 0;
            lv_draw_buf_t *img = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
            char path[512];
            snprintf(path, sizeof path, "%s/f%04d.bmp", frames_dir, frame_no++);
            if (img) { write_bmp(path, img); lv_draw_buf_destroy(img); }
        }
        if (test_id >= 0 && millis() - started > 1500) {          /* scripted tap, for checks without a screen */
            data_request_switch(test_id, test_on);
            test_id = -1;
        }
        if (snapshot && millis() - started > snap_after) {      /* let data (and any test switch) arrive */
            lv_draw_buf_t *img = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
            int rc = img ? write_bmp(snapshot, img) : -1;
            if (img) lv_draw_buf_destroy(img);
            printf(rc == 0 ? "Saved %s\n" : "Could not save %s\n", snapshot);
            return rc == 0 ? 0 : 1;
        }
        sleep_ms(wait > 30 ? 30 : (wait ? wait : 1));
    }
}
