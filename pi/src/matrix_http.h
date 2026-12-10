/**
 * matrix_http.h — the async dispatcher's HTTP transport (internal to
 * matrix_api.c; not an API for anything else).
 *
 * Two channels, one transfer each: MATRIX_HTTP_MAIN carries the main
 * queue's requests (whoami, sync, sends) one at a time, MATRIX_HTTP_MEDIA
 * the photo downloads, so a slow photo never holds up /sync or a send.
 * The dispatcher starts a transfer on a free channel, calls
 * matrix_http_tick and polls the channel from matrix_async_tick until it
 * has finished, and only then starts the next one there. The queue, the
 * send outbox, retries and callbacks all stay in matrix_api.c; a transport
 * only moves bytes. The build picks one implementation:
 *
 *   matrix_http_curl.c   curl_multi (the Pi, SDL builds, the tests)
 *   matrix_http_fetch.c  emscripten_fetch (CHATBOX_HTTP_FETCH: the
 *                        browser build, docs/web.md)
 *
 * Single-threaded: everything runs on the LVGL thread. The browser's fetch
 * callbacks run between main-loop iterations and only record the result;
 * matrix_http_poll hands it to the dispatcher on its next tick.
 */

#ifndef CHATBOX_MATRIX_HTTP_H
#define CHATBOX_MATRIX_HTTP_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    MATRIX_HTTP_MAIN = 0,   /* API calls: 20 s timeout */
    MATRIX_HTTP_MEDIA,      /* downloads: until stalled, at most 5 min */
    MATRIX_HTTP_CHANNELS,
} matrix_http_channel_t;

typedef enum {
    MATRIX_HTTP_GET = 0,
    MATRIX_HTTP_PUT,
} matrix_http_method_t;

/* A response body: malloc'd, NUL-terminated, freed by the dispatcher.
 * max: 0 = no limit, else a body over max bytes is cut off and too_big
 * set (the transfer then ends as a transport failure). */
typedef struct {
    char  *data;
    size_t size;
    size_t max;
    bool   too_big;
} matrix_http_buf_t;

/* How a finished transfer went. transport_ok false: no HTTP answer
 * (unreachable, timed out, refused by the browser's CORS check, cut off
 * at max, ...); http_code is 0 then. err: a message when !transport_ok,
 * valid until the channel's next transfer. */
typedef struct {
    bool        transport_ok;
    long        http_code;
    const char *err;
} matrix_http_result_t;

/* Set up / tear down. init returns false if the transport is unusable;
 * cleanup abandons transfers in flight (no completion is reported). */
bool matrix_http_init(void);
void matrix_http_cleanup(void);

/* Percent-encode a URL component (everything but A-Z a-z 0-9 - . _ ~).
 * NULL on OOM; free with matrix_http_free. */
char *matrix_http_escape(const char *s);
void  matrix_http_free(char *s);

/* Start a transfer on channel ch (which must be idle): `bearer` goes in an
 * Authorization header, a PUT sends `body` as application/json. The
 * response body is appended to `resp`, which must stay valid until the
 * transfer has been polled or aborted. false = could not start (nothing
 * in flight on ch afterwards). */
bool matrix_http_start(matrix_http_channel_t ch, matrix_http_method_t method,
                       const char *url, const char *bearer, const char *body,
                       matrix_http_buf_t *resp);

/* Move the transfers along (curl_multi_perform; nothing for fetch, whose
 * callbacks come from the browser). Once per dispatcher tick. */
void matrix_http_tick(void);

/* Has ch's transfer finished? true once per transfer, with *out filled. */
bool matrix_http_poll(matrix_http_channel_t ch, matrix_http_result_t *out);

/* Abandon ch's transfer, if any. No completion is reported. */
void matrix_http_abort(matrix_http_channel_t ch);

#endif /* CHATBOX_MATRIX_HTTP_H */
