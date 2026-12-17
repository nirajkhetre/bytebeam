/* LVGL settings for bytebeam-screen. Anything not set here uses LVGL's defaults. */
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_RGB565   /* the ILI9486 panel is RGB565 */
#define LV_USE_STDLIB_MALLOC LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB
#define LV_USE_OS LV_OS_NONE                  /* LVGL runs on one thread; the data thread never calls it */
#define LV_DEF_REFR_PERIOD 30                 /* the SPI link tops out near 6 full frames/s: redraw only what changes */
#define LV_DRAW_SW_COMPLEX 1                  /* rounded corners, anti-aliasing */

#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_MONTSERRAT_48 1
#define LV_FONT_DEFAULT &lv_font_montserrat_14
#define LV_USE_TINY_TTF 1                     /* renders the Tabler icon font */
#define LV_TINY_TTF_FILE_SUPPORT 0

#define LV_USE_SNAPSHOT 1                     /* --snapshot */
#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 1

#if defined(BYTEBEAM_SIM)
  #define LV_USE_SDL 1
  #define LV_SDL_INCLUDE_PATH <SDL.h>         /* SDL2's CMake target puts include/SDL2 on the path */
  #define LV_SDL_RENDER_MODE LV_DISPLAY_RENDER_MODE_DIRECT
  #define LV_SDL_BUF_COUNT 1
  #define LV_SDL_DIRECT_EXIT 1
#else
  #define LV_USE_LINUX_FBDEV 1
  #define LV_LINUX_FBDEV_RENDER_MODE LV_DISPLAY_RENDER_MODE_PARTIAL
  #define LV_LINUX_FBDEV_BUFFER_COUNT 0
  #define LV_LINUX_FBDEV_BUFFER_SIZE 60
  #define LV_USE_EVDEV 1
#endif

#endif /* LV_CONF_H */
