/**
 * matrix_http_fetch.c — the dispatcher's transport in the browser
 * (emscripten_fetch, an XMLHttpRequest underneath). The browser build
 * (CHATBOX_HTTP_FETCH, docs/web.md) links this instead of
 * matrix_http_curl.c. See matrix_http.h.
 *
 * The homeserver is usually another origin than the page, so every
 * request is a CORS request, and the Authorization header makes each one
 * preflighted (OPTIONS). Synapse answers both for the client API. A
 * request the browser refuses (no CORS headers, mixed content, unreachable
 * host) comes back as status 0: a transport error, retried like any other.
 *
 * The fetch callbacks run from the browser's event loop between main-loop
 * iterations, never in the middle of LVGL code. They only record the
 * result; matrix_http_poll reports it on the dispatcher's next tick, so
 * the async callbacks fire from matrix_async_tick, as with curl.
 */

#include "matrix_http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <emscripten/fetch.h>

#define FETCH_TIMEOUT_MS        20000   /* as curl's CURLOPT_TIMEOUT */
#define FETCH_MEDIA_TIMEOUT_MS 300000   /* a photo: as curl's 5 minutes */

typedef struct {
    emscripten_fetch_t *fetch;     /* in flight */
    bool                starting;  /* inside emscripten_fetch() */
    bool                done;      /* finished, not yet polled */
    matrix_http_result_t result;
    matrix_http_buf_t  *resp;
    char                auth[600];
    char                err[128];
} channel_t;

static channel_t g_ch[MATRIX_HTTP_CHANNELS];

static void on_finished(emscripten_fetch_t *fetch)
{
    channel_t *c = (channel_t *)fetch->userData;
    /* A fetch we abandoned (matrix_http_abort): emscripten_fetch_close
     * calls onerror on its way out. Ignore it. */
    if (!c || (fetch != c->fetch && !c->starting)) return;

    bool ok = fetch->status != 0;
    c->err[0] = '\0';
    if (ok && c->resp && fetch->numBytes > 0) {
        size_t n = (size_t)fetch->numBytes;
        if (c->resp->max && n > c->resp->max) {
            c->resp->too_big = true;
            ok = false;
            snprintf(c->err, sizeof(c->err), "response over %zu bytes", c->resp->max);
        } else {
            char *data = malloc(n + 1);
            if (data) {
                memcpy(data, fetch->data, n);
                data[n] = '\0';
                c->resp->data = data;
                c->resp->size = n;
            } else {
                fprintf(stderr, "matrix_api: out of memory for a %zu-byte response\n", n);
            }
        }
    }
    /* No HTTP answer: the browser says why only in its console (statusText
     * is meaningless here). */
    if (!ok && !c->err[0])
        snprintf(c->err, sizeof(c->err),
                 "no answer (offline, unreachable, timed out or blocked by CORS)");
    c->result.transport_ok = ok;
    c->result.http_code    = ok ? fetch->status : 0;
    c->result.err          = c->err;
    c->done  = true;
    c->fetch = NULL;
    c->resp  = NULL;
    emscripten_fetch_close(fetch);
}

bool matrix_http_init(void)
{
    return true;
}

void matrix_http_cleanup(void)
{
    for (int i = 0; i < MATRIX_HTTP_CHANNELS; i++)
        matrix_http_abort((matrix_http_channel_t)i);
}

char *matrix_http_escape(const char *s)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = strlen(s);
    char *out = malloc(3 * n + 1);
    if (!out) return NULL;
    char *o = out;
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

void matrix_http_free(char *s)
{
    free(s);
}

bool matrix_http_start(matrix_http_channel_t ch, matrix_http_method_t method,
                       const char *url, const char *bearer, const char *body,
                       matrix_http_buf_t *resp)
{
    if (ch < 0 || ch >= MATRIX_HTTP_CHANNELS) return false;
    channel_t *c = &g_ch[ch];
    if (c->fetch || c->done) return false;

    snprintf(c->auth, sizeof(c->auth), "Bearer %s", bearer ? bearer : "");
    const char *headers[] = {
        "Authorization", c->auth,
        method == MATRIX_HTTP_PUT ? "Content-Type" : NULL, "application/json",
        NULL,
    };

    emscripten_fetch_attr_t attr;
    emscripten_fetch_attr_init(&attr);
    strcpy(attr.requestMethod, method == MATRIX_HTTP_PUT ? "PUT" : "GET");
    attr.attributes     = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY;
    attr.timeoutMSecs   = ch == MATRIX_HTTP_MEDIA ? FETCH_MEDIA_TIMEOUT_MS : FETCH_TIMEOUT_MS;
    attr.requestHeaders = headers;
    attr.userData       = c;
    attr.onsuccess      = on_finished;   /* 2xx */
    attr.onerror        = on_finished;   /* everything else, status 0 included */
    if (method == MATRIX_HTTP_PUT) {
        attr.requestData     = body ? body : "";
        attr.requestDataSize = body ? strlen(body) : 0;
    }

    c->resp     = resp;
    c->starting = true;
    emscripten_fetch_t *f = emscripten_fetch(&attr, url);
    c->starting = false;
    if (c->done) return true;   /* finished (failed) synchronously */
    if (!f) {
        c->resp = NULL;
        return false;
    }
    c->fetch = f;
    return true;
}

void matrix_http_tick(void)
{
}

bool matrix_http_poll(matrix_http_channel_t ch, matrix_http_result_t *out)
{
    if (ch < 0 || ch >= MATRIX_HTTP_CHANNELS) return false;
    channel_t *c = &g_ch[ch];
    if (!c->done) return false;
    c->done = false;
    *out = c->result;
    return true;
}

void matrix_http_abort(matrix_http_channel_t ch)
{
    if (ch < 0 || ch >= MATRIX_HTTP_CHANNELS) return;
    channel_t *c = &g_ch[ch];
    emscripten_fetch_t *f = c->fetch;
    c->fetch = NULL;
    c->done  = false;
    c->resp  = NULL;
    if (f) emscripten_fetch_close(f);   /* aborts; its onerror is ignored */
}
