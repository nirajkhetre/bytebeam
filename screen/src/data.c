/* Gateway client on its own thread. LVGL is never called from here. */
#include "data.h"
#include "http.h"
#include "cJSON.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
  #include <windows.h>
  static void sleep_ms(int ms) { Sleep(ms); }
#else
  #include <unistd.h>
  static void sleep_ms(int ms) { usleep(ms * 1000); }
#endif

#define REFRESH_MS 2000

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static model_t model;
static const char *g_host, *g_port;
static bool g_demo;
static int req_id = -1;        /* one pending request at a time is plenty for a touchscreen */
static bool req_on;

static double now_s(void) { return (double)time(NULL); }

static device_t *find(model_t *m, int id)
{
    for (int i = 0; i < m->count; i++) if (m->dev[i].id == id) return &m->dev[i];
    return NULL;
}

static void copy_str(char *dst, size_t cap, const cJSON *item)
{
    snprintf(dst, cap, "%s", cJSON_IsString(item) ? item->valuestring : "");
}

static double num(const cJSON *obj, const char *key)
{
    const cJSON *v = cJSON_GetObjectItem(obj, key);
    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

static void set_message(const char *fmt, const char *a, const char *b)
{
    snprintf(model.message, sizeof model.message, fmt, a, b);
    model.message_version++;
}

/* ---------- real gateway ---------- */

static bool fetch_state(model_t *out)
{
    static char buf[64 * 1024];
    char *body;
    if (http_get(g_host, g_port, "/api/screen/state", 3000, buf, sizeof buf, &body) != 200) return false;
    cJSON *root = cJSON_Parse(body);
    if (!root) return false;

    out->online = cJSON_IsTrue(cJSON_GetObjectItem(root, "online"));
    out->controllers = (int)num(root, "controllers");
    const cJSON *off = cJSON_GetObjectItem(root, "utc_offset");
    out->has_offset = cJSON_IsNumber(off);
    out->utc_offset = out->has_offset ? (long)off->valuedouble : 0;

    out->count = 0;
    const cJSON *d;
    cJSON_ArrayForEach(d, cJSON_GetObjectItem(root, "devices")) {
        if (out->count >= MAX_DEVICES) break;
        device_t *x = &out->dev[out->count++];
        memset(x, 0, sizeof *x);
        x->id = (int)num(d, "id");
        copy_str(x->name, sizeof x->name, cJSON_GetObjectItem(d, "name"));
        copy_str(x->room, sizeof x->room, cJSON_GetObjectItem(d, "room"));
        copy_str(x->icon, sizeof x->icon, cJSON_GetObjectItem(d, "icon"));
        x->online = cJSON_IsTrue(cJSON_GetObjectItem(d, "online"));
        x->on = cJSON_IsTrue(cJSON_GetObjectItem(d, "on"));
        x->changed_at = num(d, "changed_at");
    }

    const cJSON *usage = cJSON_GetObjectItem(root, "usage_today");
    for (int i = 0; i < out->count; i++) {
        char key[16];
        snprintf(key, sizeof key, "%d", out->dev[i].id);
        out->dev[i].usage_min = (int)num(usage, key);
    }

    const cJSON *cfg = cJSON_GetObjectItem(root, "config");
    out->has_cfg = cJSON_IsObject(cfg);
    if (out->has_cfg) {
        screen_cfg_t *c = &out->cfg;
        c->weather = cJSON_IsTrue(cJSON_GetObjectItem(cfg, "weather"));
        c->takeover = cJSON_IsTrue(cJSON_GetObjectItem(cfg, "takeover"));
        c->takeover_s = (int)num(cfg, "takeover_seconds");
        c->sleep_min = (int)num(cfg, "sleep_minutes");
        c->widget_count = 0;
        const cJSON *w;
        cJSON_ArrayForEach(w, cJSON_GetObjectItem(cfg, "widgets"))
            if (c->widget_count < 3 && cJSON_IsString(w)) copy_str(c->widgets[c->widget_count++], sizeof c->widgets[0], w);
    }

    const cJSON *wx = cJSON_GetObjectItem(root, "weather");
    weather_t *x = &out->weather;
    x->has = cJSON_IsObject(wx);
    if (x->has) {
        copy_str(x->location, sizeof x->location, cJSON_GetObjectItem(wx, "location"));
        x->temp = num(wx, "temp"); x->feels = num(wx, "feels"); x->high = num(wx, "high"); x->low = num(wx, "low");
        x->humidity = (int)num(wx, "humidity"); x->code = (int)num(wx, "code");
        x->is_day = cJSON_IsTrue(cJSON_GetObjectItem(wx, "is_day"));
        const cJSON *u = cJSON_GetObjectItem(wx, "units");
        x->units = cJSON_IsString(u) && u->valuestring[0] == 'f' ? 'f' : 'c';
    }

    const cJSON *n = cJSON_GetObjectItem(root, "next_schedule");
    out->has_next = cJSON_IsObject(n);
    if (out->has_next) {
        out->next_at = num(n, "at");
        copy_str(out->next_label, sizeof out->next_label, cJSON_GetObjectItem(n, "label"));
    }
    cJSON_Delete(root);
    return true;
}

static void send_switch(int id, bool on, const char *name)
{
    static char buf[8 * 1024];
    char path[64], *body;
    snprintf(path, sizeof path, "/api/screen/set/%d/%d", id, on ? 1 : 0);
    /* The gateway waits up to 3 s for the controller to confirm. */
    int status = http_get(g_host, g_port, path, 8000, buf, sizeof buf, &body);
    cJSON *root = status == 200 ? cJSON_Parse(body) : NULL;
    const cJSON *outcome = root ? cJSON_GetObjectItem(root, "outcome") : NULL;
    if (!cJSON_IsString(outcome) || strcmp(outcome->valuestring, "reported") != 0) {
        const cJSON *detail = root ? cJSON_GetObjectItem(root, "detail") : NULL;
        pthread_mutex_lock(&lock);
        set_message("%s: %s", name, cJSON_IsString(detail) ? detail->valuestring
                                     : status < 0 ? "ByteBeam did not answer" : "the switch was not confirmed");
        pthread_mutex_unlock(&lock);
    }
    cJSON_Delete(root);
}

/* ---------- demo ---------- */

static void demo_init(model_t *m)
{
    static const struct { const char *name, *room, *icon; bool on; int ago_min, usage; } d[] = {
        {"Fan", "Bedroom", "fan", false, 0, 95},
        {"Outside light", "Garden", "lightbulb", true, 157, 157},
        {"Hall light", "Hall", "lamp-floor", false, 0, 44},
        {"Computer room light", "Study", "monitor", true, 62, 210},
    };
    m->online = true;
    m->controllers = 1;
    m->count = (int)(sizeof d / sizeof d[0]);
    for (int i = 0; i < m->count; i++) {
        device_t *x = &m->dev[i];
        x->id = i + 1;
        snprintf(x->name, sizeof x->name, "%s", d[i].name);
        snprintf(x->room, sizeof x->room, "%s", d[i].room);
        snprintf(x->icon, sizeof x->icon, "%s", d[i].icon);
        x->online = true;
        x->on = d[i].on;
        x->changed_at = d[i].ago_min ? now_s() - d[i].ago_min * 60 : 0;
        x->usage_min = d[i].usage;
    }
    m->has_cfg = true;
    m->cfg = (screen_cfg_t){ .weather = true, .widget_count = 3, .takeover = true, .takeover_s = 5, .sleep_min = 0 };
    snprintf(m->cfg.widgets[0], sizeof m->cfg.widgets[0], "on_now");
    snprintf(m->cfg.widgets[1], sizeof m->cfg.widgets[1], "quick:1");
    snprintf(m->cfg.widgets[2], sizeof m->cfg.widgets[2], "next_schedule");
    m->weather = (weather_t){ .has = true, .location = "Pune", .temp = 24.4, .feels = 25.7, .high = 33.1, .low = 17.6,
                              .humidity = 64, .code = 3, .is_day = false, .units = 'c' };
    m->has_next = true;
    m->next_at = now_s() + 108 * 60;
    snprintf(m->next_label, sizeof m->next_label, "Hall light off");
}

/* ---------- thread ---------- */

static void *worker(void *arg)
{
    (void)arg;
    double last = -1e9;
    for (;;) {
        pthread_mutex_lock(&lock);
        int id = req_id;
        bool on = req_on;
        char name[48] = "";
        device_t *dev = find(&model, id);
        if (dev) snprintf(name, sizeof name, "%s", dev->name);
        pthread_mutex_unlock(&lock);

        if (id >= 0) {
            if (g_demo) {
                sleep_ms(700);                                     /* about what a real confirmation takes */
                pthread_mutex_lock(&lock);
                device_t *x = find(&model, id);
                if (x) { x->on = on; x->changed_at = now_s(); }
                pthread_mutex_unlock(&lock);
            } else {
                send_switch(id, on, name);
            }
            last = -1e9;                                           /* refresh right away */
        }

        if (now_s() * 1000 - last >= REFRESH_MS || id >= 0) {
            model_t fresh;
            bool ok = true;
            pthread_mutex_lock(&lock);
            fresh = model;
            pthread_mutex_unlock(&lock);
            if (!g_demo) ok = fetch_state(&fresh);
            last = now_s() * 1000;

            pthread_mutex_lock(&lock);
            if (id >= 0 && req_id == id) req_id = -1;
            if (ok) {
                fresh.reachable = true;
                for (int i = 0; i < fresh.count; i++)              /* keep "checking" on a queued request */
                    fresh.dev[i].pending = (req_id >= 0 && fresh.dev[i].id == req_id);
                fresh.version = model.version + 1;
                fresh.message_version = model.message_version;
                memcpy(fresh.message, model.message, sizeof fresh.message);
                model = fresh;
            } else if (model.reachable || model.version == 0) {
                model.reachable = false;
                model.version++;
            }
            pthread_mutex_unlock(&lock);
        }
        sleep_ms(50);
    }
    return NULL;
}

void data_start(const char *host, const char *port, bool demo)
{
    g_host = host;
    g_port = port;
    g_demo = demo;
    http_init();
    if (demo) { demo_init(&model); model.reachable = true; model.version = 1; }
    pthread_t t;
    pthread_create(&t, NULL, worker, NULL);
    pthread_detach(t);
}

bool data_snapshot(model_t *out, unsigned *seen)
{
    pthread_mutex_lock(&lock);
    bool changed = model.version != *seen || model.message_version != out->message_version;
    if (changed) { *out = model; *seen = model.version; }
    pthread_mutex_unlock(&lock);
    return changed;
}

void data_request_switch(int id, bool on)
{
    pthread_mutex_lock(&lock);
    if (req_id < 0) {
        req_id = id;
        req_on = on;
        device_t *x = find(&model, id);
        if (x) x->pending = true;
        model.version++;
    }
    pthread_mutex_unlock(&lock);
}
