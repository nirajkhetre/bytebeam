#pragma once
#include <stdbool.h>

#define MAX_DEVICES 32

typedef struct {
    int id;
    char name[48], room[48], icon[24];
    bool online, on;
    bool pending;          /* a switch request is on its way */
    double changed_at;     /* last reported change, unix seconds (0 = unknown) */
    int usage_min;         /* minutes on today */
} device_t;

typedef struct {
    bool has;
    char location[48];
    double temp, feels, high, low;
    int humidity, code;    /* code: WMO weather code */
    bool is_day;
    char units;            /* 'c' or 'f' */
} weather_t;

/* What the user chose in the web dashboard (Settings > Touchscreen). */
typedef struct {
    bool weather;
    int widget_count;
    char widgets[3][24];   /* on_now, next_schedule, usage_today, controllers, quick:<id> */
    bool takeover;
    int takeover_s;
    int sleep_min;
} screen_cfg_t;

typedef struct {
    bool reachable;        /* the gateway answered the last request */
    bool online;           /* every controller is online */
    int controllers;
    long utc_offset;       /* home timezone offset from the gateway, seconds */
    bool has_offset;
    int count;
    device_t dev[MAX_DEVICES];
    bool has_next;
    double next_at;
    char next_label[96];
    bool has_cfg;
    screen_cfg_t cfg;
    weather_t weather;
    unsigned version;      /* bumps whenever anything above changes */
    char message[160];     /* last error to show briefly */
    unsigned message_version;
} model_t;

/* host/port: the gateway (normally 127.0.0.1:8000). demo: built-in fake devices instead. */
void data_start(const char *host, const char *port, bool demo);

/* Copies the model if its version differs from *seen; returns true when it did. */
bool data_snapshot(model_t *out, unsigned *seen);

/* Ask for a device to be switched; the tile shows "checking" until the controller confirms. */
void data_request_switch(int id, bool on);
