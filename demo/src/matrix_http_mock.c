/**
 * matrix_http_mock.c — the demo's homeserver, inside the page (demo/,
 * never part of the firmware: demo/build.sh copies it into a scratch copy
 * of pi/src and demo/firmware.patch links it instead of
 * matrix_http_fetch.c).
 *
 * It implements matrix_http.h, so everything above it is the real
 * firmware: the dispatcher, the send outbox and its retries, /sync into
 * msg_cache, the chat UI. It answers what the kiosk asks for:
 *
 *   GET  .../account/whoami                 @kiosk:demo
 *   GET  .../sync[?since=N]                 the rooms below; new events
 *   PUT  .../rooms/<id>/send/m.room.message/<txn>   stored + echoed, and
 *                                           the contact answers a moment later
 *   GET  .../media/download/demo/<name>     /demo/media/<name>.png (packed)
 *
 * Each answer arrives after a short, made-up network delay. With the
 * page's Wi-Fi switch off (demo_set_online(0)) nothing answers: requests
 * fail as transport errors, so sends wait in the outbox and turn red, and
 * go out when it's back on, as on the kiosk.
 *
 * Single-threaded like the rest: start() records, poll() delivers once the
 * delay has passed.
 */

#include "matrix_http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <emscripten.h>

#include "cJSON.h"

#define ME          "@kiosk:demo"
#define MAX_EVENTS  512
#define MEDIA_DIR   "/demo/media"
#define NUDGE_AFTER_MS 25000.0   /* Dad writes on his own, once */

/* ---- The rooms ---------------------------------------------------------- */

typedef struct {
    bool        mine;
    const char *text;       /* NULL: the photo below */
} canned_msg_t;

typedef struct {
    const char         *room_id;
    const char         *sender;
    const canned_msg_t *hist;
    int                 hist_n;
    const char *const  *replies;
    int                 replies_n;
    int                 reply_next;
} room_t;

static const canned_msg_t k_hist_mom[] = {
    { false, "Good morning sweetheart! \xE2\x98\x80" },
    { true,  "Morning mom! \xF0\x9F\x98\x80" },
    { false, "Don't forget your swimming bag today" },
    { true,  "I won't! Can we have pizza tonight? \xF0\x9F\x8D\x95" },
    { false, "Only if you finish your homework \xF0\x9F\x98\x89" },
    { true,  "Deal \xF0\x9F\x91\x8D" },
};
static const canned_msg_t k_hist_dad[] = {
    { false, "Look where I am today!" },
    { false, NULL },                                    /* the boat photo */
    { true,  "A boat!!! \xE2\x9B\xB5 Can I come next time?" },
    { false, "Of course! I'm at the shop now. Cookies or ice cream?" },
    { true,  "COOKIES \xF0\x9F\x8D\xAA\xF0\x9F\x8D\xAA\xF0\x9F\x8D\xAA" },
    { false, "Cookies it is \xF0\x9F\x98\x82" },
};
static const canned_msg_t k_hist_yiayia[] = {
    { false, "Καλημέρα αγάπη μου! \xE2\x9D\xA4" },
    { true,  "Καλημέρα γιαγιά! \xF0\x9F\xA4\x97" },
    { false, "Θα έρθεις την Κυριακή; Φτιάχνω μουσακά" },
    { true,  "Ναι! \xF0\x9F\x98\x8D" },
};
static const canned_msg_t k_hist_mamie[] = {
    { false, "Coucou mon chéri ! \xF0\x9F\x8C\xBB" },
    { true,  "Bonjour Mamie ! J'ai dessiné un chat \xF0\x9F\x90\xB1" },
    { false, "Oh, il est très beau ! Tu me l'envoies ?" },
};

static const char *const k_reply_mom[] = {
    "Love you too! \xE2\x9D\xA4",
    "That's wonderful \xF0\x9F\x98\x8A",
    "Ha ha! \xF0\x9F\x98\x82",
    "OK, see you after school \xF0\x9F\x91\x8B",
};
static const char *const k_reply_dad[] = {
    "Cool! \xF0\x9F\x91\x8D",
    "Ha ha, good one \xF0\x9F\x98\x82",
    "Rocket mode! \xF0\x9F\x9A\x80",
    "See you soon, champ",
};
static const char *const k_reply_yiayia[] = {
    "Μπράβο παιδί μου! \xF0\x9F\x91\x8F",
    "Σ' αγαπώ πολύ \xE2\x9D\xA4",
    "Τι ωραία! \xF0\x9F\x98\x8D",
    "Φιλάκια πολλά \xF0\x9F\x98\x98",
};
static const char *const k_reply_mamie[] = {
    "Bisous mon trésor \xF0\x9F\x98\x98",
    "Très bien ! \xF0\x9F\x91\x8F",
    "Ah, c'est génial ! \xF0\x9F\x8C\x88",
    "À dimanche ! \xF0\x9F\x91\x8B",
};

#define N_(a) ((int)(sizeof(a) / sizeof((a)[0])))
static room_t g_rooms[] = {
    { "!mom:demo",    "@mom:demo",    k_hist_mom,    N_(k_hist_mom),    k_reply_mom,    N_(k_reply_mom),    0 },
    { "!dad:demo",    "@dad:demo",    k_hist_dad,    N_(k_hist_dad),    k_reply_dad,    N_(k_reply_dad),    0 },
    { "!yiayia:demo", "@yiayia:demo", k_hist_yiayia, N_(k_hist_yiayia), k_reply_yiayia, N_(k_reply_yiayia), 0 },
    { "!mamie:demo",  "@mamie:demo",  k_hist_mamie,  N_(k_hist_mamie),  k_reply_mamie,  N_(k_reply_mamie),  0 },
};
#define N_ROOMS N_(g_rooms)

/* ---- The timeline ------------------------------------------------------- */

/* Every event the server has: seq > 0 once visible to /sync (in seq
 * order); seq 0 = scheduled for due_ms (a contact typing their answer). */
typedef struct {
    int     room;
    int     seq;
    double  due_ms;
    cJSON  *event;
} event_t;

static event_t g_events[MAX_EVENTS];
static int     g_n_events;
static int     g_seq;
static int     g_event_id;
static bool    g_started;
static bool    g_nudged;
static double  g_t0;
static bool    g_online = true;
static unsigned g_rand = 12345;

static double now_ms(void) { return emscripten_get_now(); }

static int rnd(int span)
{
    g_rand = g_rand * 1103515245u + 12345u;
    return span > 0 ? (int)((g_rand >> 16) % (unsigned)span) : 0;
}

/* Wall-clock ms, for origin_server_ts. */
static double wall_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)(ts.tv_nsec / 1000000);
}

static cJSON *text_event(int room, bool mine, const char *text, double ts)
{
    char id[32];
    snprintf(id, sizeof(id), "$demo%d", ++g_event_id);
    cJSON *e = cJSON_CreateObject();
    cJSON_AddStringToObject(e, "type", "m.room.message");
    cJSON_AddStringToObject(e, "event_id", id);
    cJSON_AddStringToObject(e, "sender", mine ? ME : g_rooms[room].sender);
    cJSON_AddNumberToObject(e, "origin_server_ts", ts);
    cJSON *c = cJSON_AddObjectToObject(e, "content");
    cJSON_AddStringToObject(c, "msgtype", "m.text");
    cJSON_AddStringToObject(c, "body", text);
    return e;
}

static cJSON *photo_event(int room, double ts)
{
    char id[32];
    snprintf(id, sizeof(id), "$demo%d", ++g_event_id);
    cJSON *e = cJSON_CreateObject();
    cJSON_AddStringToObject(e, "type", "m.room.message");
    cJSON_AddStringToObject(e, "event_id", id);
    cJSON_AddStringToObject(e, "sender", g_rooms[room].sender);
    cJSON_AddNumberToObject(e, "origin_server_ts", ts);
    cJSON *c = cJSON_AddObjectToObject(e, "content");
    cJSON_AddStringToObject(c, "msgtype", "m.image");
    cJSON_AddStringToObject(c, "body", "boat.png");
    cJSON_AddStringToObject(c, "url", "mxc://demo/boat");
    cJSON *info = cJSON_AddObjectToObject(c, "info");
    cJSON_AddStringToObject(info, "mimetype", "image/png");
    cJSON_AddNumberToObject(info, "w", 1200);
    cJSON_AddNumberToObject(info, "h", 900);
    return e;
}

/* Add an event: visible now (due 0) or at due_ms. */
static void add_event(int room, cJSON *event, double due_ms)
{
    if (g_n_events >= MAX_EVENTS) {     /* a very long visit: forget the oldest */
        cJSON_Delete(g_events[0].event);
        memmove(&g_events[0], &g_events[1], sizeof(g_events[0]) * (MAX_EVENTS - 1));
        g_n_events--;
    }
    event_t *e = &g_events[g_n_events++];
    e->room   = room;
    e->event  = event;
    e->due_ms = due_ms;
    e->seq    = due_ms > 0 ? 0 : ++g_seq;
}

/* The histories, an hour ago up to a few minutes ago. */
static void seed(void)
{
    g_started = true;
    g_t0 = now_ms();
    double now = wall_ms();
    for (int r = 0; r < N_ROOMS; r++) {
        const room_t *room = &g_rooms[r];
        for (int i = 0; i < room->hist_n; i++) {
            double ts = now - (double)(room->hist_n - i) * 7 * 60000 - (double)r * 60000;
            const canned_msg_t *m = &room->hist[i];
            add_event(r, m->text ? text_event(r, m->mine, m->text, ts) : photo_event(r, ts), 0);
        }
    }
}

/* Scheduled events whose time has come become visible, in time order. */
static void release_due(void)
{
    double now = now_ms();
    if (!g_nudged && g_started && now - g_t0 > NUDGE_AFTER_MS) {
        g_nudged = true;
        add_event(1, text_event(1, false, "Did you finish your homework? \xF0\x9F\x93\x9A",
                                wall_ms()), 0);
    }
    for (;;) {
        event_t *next = NULL;
        for (int i = 0; i < g_n_events; i++) {
            event_t *e = &g_events[i];
            if (e->seq == 0 && e->due_ms <= now && (!next || e->due_ms < next->due_ms))
                next = e;
        }
        if (!next) break;
        next->seq = ++g_seq;
        cJSON_ReplaceItemInObject(next->event, "origin_server_ts", cJSON_CreateNumber(wall_ms()));
    }
}

/* ---- Requests ----------------------------------------------------------- */

static int room_index(const char *room_id)
{
    for (int r = 0; r < N_ROOMS; r++)
        if (strcmp(g_rooms[r].room_id, room_id) == 0) return r;
    return -1;
}

static void url_decode(const char *s, size_t n, char *out, size_t out_n)
{
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < out_n; i++) {
        if (s[i] == '%' && i + 2 < n) {
            char hex[3] = { s[i + 1], s[i + 2], 0 };
            out[o++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else {
            out[o++] = s[i];
        }
    }
    out[o] = '\0';
}

static char *sync_body(const char *url)
{
    if (!g_started) seed();
    release_due();
    int since = 0;
    const char *q = strstr(url, "since=");
    if (q) since = atoi(q + 6);

    cJSON *root = cJSON_CreateObject();
    char nb[16];
    snprintf(nb, sizeof(nb), "%d", g_seq);
    cJSON_AddStringToObject(root, "next_batch", nb);
    cJSON *join = cJSON_AddObjectToObject(cJSON_AddObjectToObject(root, "rooms"), "join");
    for (int r = 0; r < N_ROOMS; r++) {
        cJSON *events = NULL;
        for (int i = 0; i < g_n_events; i++) {
            const event_t *e = &g_events[i];
            if (e->room != r || e->seq == 0 || e->seq <= since) continue;
            if (!events) {
                cJSON *room = cJSON_AddObjectToObject(join, g_rooms[r].room_id);
                cJSON *tl = cJSON_AddObjectToObject(room, "timeline");
                cJSON_AddBoolToObject(tl, "limited", false);
                events = cJSON_AddArrayToObject(tl, "events");
            }
            cJSON_AddItemToArray(events, cJSON_Duplicate(e->event, 1));
        }
    }
    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return s;
}

/* PUT .../rooms/<id>/send/m.room.message/<txn>: NULL = not a send we know. */
static char *send_body(const char *path, const char *body, long *code)
{
    const char *p = strstr(path, "/rooms/");
    const char *s = p ? strstr(p, "/send/m.room.message/") : NULL;
    if (!s) return NULL;
    char room_id[128], txn[128];
    p += strlen("/rooms/");
    url_decode(p, (size_t)(s - p), room_id, sizeof(room_id));
    const char *t = s + strlen("/send/m.room.message/");
    url_decode(t, strlen(t), txn, sizeof(txn));
    int r = room_index(room_id);
    cJSON *content = body ? cJSON_Parse(body) : NULL;
    const cJSON *text = cJSON_GetObjectItemCaseSensitive(content, "body");
    if (r < 0 || !cJSON_IsString(text)) {
        cJSON_Delete(content);
        *code = r < 0 ? 403 : 400;
        return strdup(r < 0 ? "{\"errcode\":\"M_FORBIDDEN\"}" : "{\"errcode\":\"M_BAD_JSON\"}");
    }
    if (!g_started) seed();

    /* The echo, as the sending device sees it, and the answer. */
    cJSON *echo = text_event(r, true, text->valuestring, wall_ms());
    cJSON_AddStringToObject(cJSON_AddObjectToObject(echo, "unsigned"), "transaction_id", txn);
    char out[96];
    snprintf(out, sizeof(out), "{\"event_id\":\"%s\"}",
             cJSON_GetObjectItemCaseSensitive(echo, "event_id")->valuestring);
    add_event(r, echo, 0);
    room_t *room = &g_rooms[r];
    const char *reply = room->replies[room->reply_next++ % room->replies_n];
    add_event(r, text_event(r, false, reply, 0), now_ms() + 1400 + rnd(1600));
    cJSON_Delete(content);
    *code = 200;
    return strdup(out);
}

/* GET .../media/download/demo/<name>: the packed /demo/media/<name>.png. */
static char *media_body(const char *path, size_t *len, long *code)
{
    const char *p = strstr(path, "/download/demo/");
    *code = 404;
    if (!p) return NULL;
    char name[64], file[128];
    url_decode(p + strlen("/download/demo/"), strlen(p + strlen("/download/demo/")),
               name, sizeof(name));
    if (strchr(name, '/') || strchr(name, '.')) return NULL;
    snprintf(file, sizeof(file), MEDIA_DIR "/%s.png", name);
    FILE *f = fopen(file, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *data = n > 0 ? malloc((size_t)n + 1) : NULL;
    if (data && fread(data, 1, (size_t)n, f) == (size_t)n) {
        data[n] = '\0';
        *len = (size_t)n;
        *code = 200;
    } else {
        free(data);
        data = NULL;
    }
    fclose(f);
    return data;
}

/* ---- matrix_http.h ------------------------------------------------------ */

typedef struct {
    bool               busy;
    double             done_at;
    bool               ok;
    long               code;
    char              *body;
    size_t             len;
    matrix_http_buf_t *resp;
    char               err[64];
} channel_t;

static channel_t g_ch[MATRIX_HTTP_CHANNELS];

bool matrix_http_init(void) { return true; }

void matrix_http_cleanup(void)
{
    for (int i = 0; i < MATRIX_HTTP_CHANNELS; i++)
        matrix_http_abort((matrix_http_channel_t)i);
}

char *matrix_http_escape(const char *s)
{
    static const char hex[] = "0123456789ABCDEF";
    char *out = malloc(3 * strlen(s) + 1), *o = out;
    if (!out) return NULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~') {
            *o++ = (char)c;
        } else {
            *o++ = '%';
            *o++ = hex[c >> 4];
            *o++ = hex[c & 0x0F];
        }
    }
    *o = '\0';
    return out;
}

void matrix_http_free(char *s) { free(s); }

bool matrix_http_start(matrix_http_channel_t ch, matrix_http_method_t method,
                       const char *url, const char *bearer, const char *body,
                       matrix_http_buf_t *resp)
{
    (void)bearer;
    if (ch < 0 || ch >= MATRIX_HTTP_CHANNELS || g_ch[ch].busy) return false;
    channel_t *c = &g_ch[ch];
    memset(c, 0, sizeof(*c));
    c->busy = true;
    c->resp = resp;

    if (!g_online) {                     /* Wi-Fi off: no answer */
        c->done_at = now_ms() + 800;
        snprintf(c->err, sizeof(c->err), "no answer (the demo's Wi-Fi is off)");
        return true;
    }

    const char *path = strstr(url, "/_matrix/");
    path = path ? path : url;
    c->ok = true;
    c->code = 404;
    double delay = 80 + rnd(120);
    if (method == MATRIX_HTTP_PUT) {
        c->body = send_body(path, body, &c->code);
        delay = 400 + rnd(600);          /* pale bubble → delivered */
    } else if (strstr(path, "/account/whoami")) {
        c->body = strdup("{\"user_id\":\"" ME "\",\"device_id\":\"DEMO\"}");
        c->code = 200;
    } else if (strstr(path, "/sync")) {
        c->body = sync_body(path);
        c->code = 200;
    } else if (strstr(path, "/media/")) {
        c->body = media_body(path, &c->len, &c->code);
        delay = 300 + rnd(400);
    }
    if (!c->body) c->body = strdup("{\"errcode\":\"M_NOT_FOUND\"}");
    if (!c->len) c->len = strlen(c->body);
    c->done_at = now_ms() + delay;
    return true;
}

void matrix_http_tick(void)
{
    release_due();
}

bool matrix_http_poll(matrix_http_channel_t ch, matrix_http_result_t *out)
{
    if (ch < 0 || ch >= MATRIX_HTTP_CHANNELS) return false;
    channel_t *c = &g_ch[ch];
    if (!c->busy || now_ms() < c->done_at) return false;
    if (c->ok && c->resp) {
        if (c->resp->max && c->len > c->resp->max) {
            c->resp->too_big = true;
            c->ok = false;
            snprintf(c->err, sizeof(c->err), "too large");
        } else {
            c->resp->data = c->body;     /* the dispatcher frees it */
            c->resp->size = c->len;
            c->body = NULL;
        }
    }
    free(c->body);
    out->transport_ok = c->ok;
    out->http_code    = c->ok ? c->code : 0;
    out->err          = c->err;
    c->busy = false;
    c->body = NULL;
    c->resp = NULL;
    return true;
}

void matrix_http_abort(matrix_http_channel_t ch)
{
    if (ch < 0 || ch >= MATRIX_HTTP_CHANNELS) return;
    free(g_ch[ch].body);
    memset(&g_ch[ch], 0, sizeof(g_ch[ch]));
}

/* ---- The page's Wi-Fi switch -------------------------------------------- */

EMSCRIPTEN_KEEPALIVE void demo_set_online(int online)
{
    g_online = online != 0;
    fprintf(stderr, "demo: Wi-Fi %s\n", g_online ? "on" : "off");
}

EMSCRIPTEN_KEEPALIVE int demo_is_online(void) { return g_online; }
