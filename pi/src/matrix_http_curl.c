/**
 * matrix_http_curl.c — the dispatcher's transport on the Pi and the
 * desktop: one curl_multi with an easy handle per channel. See
 * matrix_http.h.
 *
 * The easy handles are reused across requests so libcurl keeps the TCP
 * connection and TLS session alive between polls; curl_easy_reset()
 * between transfers clears the request's options, not the connection
 * cache.
 */

#include "matrix_http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <curl/curl.h>

typedef struct {
    CURL              *easy;
    struct curl_slist *headers;    /* lifetime: in flight only */
    matrix_http_buf_t *resp;
    bool               busy;       /* on g_multi */
    bool               done;       /* finished, not yet polled */
    matrix_http_result_t result;
    char               err[CURL_ERROR_SIZE];
} channel_t;

static CURLM    *g_multi = NULL;
static channel_t g_ch[MATRIX_HTTP_CHANNELS];
static bool      g_global_init = false;

static size_t write_callback(void *ptr, size_t size, size_t nmemb, void *userdata)
{
    size_t bytes = size * nmemb;
    matrix_http_buf_t *buf = (matrix_http_buf_t *)userdata;
    if (buf->max && buf->size + bytes > buf->max) {
        buf->too_big = true;
        return 0;      /* curl aborts with CURLE_WRITE_ERROR */
    }

    char *tmp = realloc(buf->data, buf->size + bytes + 1);
    if (!tmp) {
        fprintf(stderr, "matrix_api: out of memory in write_callback\n");
        return 0;
    }
    buf->data = tmp;
    memcpy(buf->data + buf->size, ptr, bytes);
    buf->size += bytes;
    buf->data[buf->size] = '\0';
    return bytes;
}

bool matrix_http_init(void)
{
    if (g_multi) return true;
    if (!g_global_init) {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        g_global_init = true;
    }
    memset(g_ch, 0, sizeof(g_ch));
    for (int i = 0; i < MATRIX_HTTP_CHANNELS; i++) {
        g_ch[i].easy = curl_easy_init();
        if (!g_ch[i].easy) {
            fprintf(stderr, "matrix_api: curl_easy_init failed\n");
            matrix_http_cleanup();
            return false;
        }
    }
    g_multi = curl_multi_init();
    if (!g_multi) {
        fprintf(stderr, "matrix_async: curl_multi_init failed\n");
        matrix_http_cleanup();
        return false;
    }
    return true;
}

void matrix_http_cleanup(void)
{
    for (int i = 0; i < MATRIX_HTTP_CHANNELS; i++) {
        matrix_http_abort((matrix_http_channel_t)i);
        if (g_ch[i].easy) curl_easy_cleanup(g_ch[i].easy);
        g_ch[i].easy = NULL;
    }
    if (g_multi) {
        curl_multi_cleanup(g_multi);
        g_multi = NULL;
    }
    if (g_global_init) {
        curl_global_cleanup();
        g_global_init = false;
    }
}

char *matrix_http_escape(const char *s)
{
    /* The handle is only a formality (ignored since libcurl 7.82). */
    char *esc = curl_easy_escape(g_ch[MATRIX_HTTP_MAIN].easy, s, 0);
    if (!esc) return NULL;
    char *out = strdup(esc);     /* callers free with matrix_http_free */
    curl_free(esc);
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
    if (ch < 0 || ch >= MATRIX_HTTP_CHANNELS || !g_multi) return false;
    channel_t *c = &g_ch[ch];
    if (!c->easy || c->busy || c->done) return false;

    CURL *h = c->easy;
    curl_easy_reset(h);

    char auth[600];
    snprintf(auth, sizeof(auth), "Authorization: Bearer %s", bearer ? bearer : "");
    c->headers = curl_slist_append(NULL, auth);

    c->err[0] = '\0';
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, c->err);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, resp);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 2L);
    /* 20s is intentional: the async dispatcher means a slow response no
     * longer blocks the UI thread, so we want headroom for slow VPN or
     * mobile links. Do not lower without restoring blocking-call protection. */
    curl_easy_setopt(h, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(h, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    if (ch == MATRIX_HTTP_MEDIA) {
        /* A photo can take longer than an API call: give up only when the
         * transfer stalls (under 1 KB/s for 20 s) or after 5 minutes. */
        curl_easy_setopt(h, CURLOPT_TIMEOUT, 300L);
        curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 20L);
        curl_easy_setopt(h, CURLOPT_MAXREDIRS, 5L);
        if (resp->max)
            curl_easy_setopt(h, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)resp->max);
    }

    if (method == MATRIX_HTTP_PUT) {
        c->headers = curl_slist_append(c->headers, "Content-Type: application/json");
        curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, "PUT");
        curl_easy_setopt(h, CURLOPT_POSTFIELDS, body ? body : "");
    }
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, c->headers);

    CURLMcode mc = curl_multi_add_handle(g_multi, h);
    if (mc != CURLM_OK) {
        fprintf(stderr, "matrix_async: curl_multi_add_handle: %s\n",
                curl_multi_strerror(mc));
        curl_slist_free_all(c->headers);
        c->headers = NULL;
        return false;
    }
    c->resp = resp;
    c->busy = true;
    return true;
}

/* Take ch's handle off the multi and free what the transfer held. */
static void channel_finish(channel_t *c)
{
    if (c->busy && g_multi) curl_multi_remove_handle(g_multi, c->easy);
    if (c->headers) curl_slist_free_all(c->headers);
    c->headers = NULL;
    c->busy = false;
}

void matrix_http_tick(void)
{
    if (!g_multi) return;

    int still_running = 0;
    curl_multi_perform(g_multi, &still_running);

    int n_msgs = 0;
    CURLMsg *msg;
    while ((msg = curl_multi_info_read(g_multi, &n_msgs)) != NULL) {
        if (msg->msg != CURLMSG_DONE) continue;
        for (int i = 0; i < MATRIX_HTTP_CHANNELS; i++) {
            channel_t *c = &g_ch[i];
            if (!c->busy || msg->easy_handle != c->easy) continue;
            CURLcode res = msg->data.result;
            long code = 0;
            curl_easy_getinfo(c->easy, CURLINFO_RESPONSE_CODE, &code);
            if (res == CURLE_FILESIZE_EXCEEDED && c->resp) c->resp->too_big = true;
            c->result.transport_ok = res == CURLE_OK;
            c->result.http_code    = res == CURLE_OK ? code : 0;
            if (res != CURLE_OK && !c->err[0])
                snprintf(c->err, sizeof(c->err), "%s", curl_easy_strerror(res));
            c->result.err = c->err;
            channel_finish(c);
            c->resp = NULL;
            c->done = true;
            break;
        }
    }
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
    channel_finish(c);
    c->resp = NULL;
    c->done = false;
}
