/**
 * demo_player.c — the demo's player (demo/, not the firmware): player.h semantics over the
 * browser's <audio> element (docs/player-spec.md §9 is mpv; this is not).
 *
 * The music UI drives it through a music_player_ops_t table, exactly as it
 * drives the real player. Tracks are files in Emscripten's MEMFS (packed
 * with --preload-file); each one is handed to <audio> as a Blob URL the
 * first time it plays.
 *
 * Like player.c, callbacks fire only from demo_player_tick() (an lv_timer
 * in main.c, added by demo/firmware.patch), never from inside an operation, and position changes
 * are coalesced to one callback per PLAYER_POS_INTERVAL_MS.
 *
 * Browsers only let a page start sound after the person has interacted
 * with it. Every play here follows a key press (Enter on a song), so that
 * holds; if the browser still refuses, the state drops to paused.
 *
 * Emscripten only (EM_JS).
 */

#include "demo_player.h"

#include <stdio.h>
#include <string.h>

#include <emscripten.h>

/* ---- The <audio> element ------------------------------------------------- */

EM_JS(void, js_audio_init, (void), {
    if (Module.chatboxAudio) return;
    var a = new Audio();
    a.preload = 'auto';
    Module.chatboxAudio = a;
    Module.chatboxAudioEnded = 0;
    Module.chatboxAudioUrls = {};
    a.addEventListener('ended', function() { Module.chatboxAudioEnded = 1; });
});

EM_JS(int, js_audio_load, (const char *path, int play), {
    var p = UTF8ToString(path);
    var a = Module.chatboxAudio;
    var url = Module.chatboxAudioUrls[p];
    if (!url) {
        var types = { mp3: 'audio/mpeg', ogg: 'audio/ogg', oga: 'audio/ogg',
                      opus: 'audio/ogg', m4a: 'audio/mp4', flac: 'audio/flac',
                      wav: 'audio/wav' };
        var ext = p.split('.').pop().toLowerCase();
        try {
            var data = FS.readFile(p);
            url = URL.createObjectURL(new Blob([data], { type: types[ext] || 'audio/mpeg' }));
        } catch (e) {
            console.warn('demo_player: cannot read ' + p, e);
            return 0;
        }
        Module.chatboxAudioUrls[p] = url;
    }
    Module.chatboxAudioEnded = 0;
    a.src = url;
    a.currentTime = 0;
    if (play) {
        var pr = a.play();
        if (pr) pr.catch(function(e) { console.warn('demo_player: play refused', e); });
    } else {
        a.pause();
    }
    return 1;
});

EM_JS(void, js_audio_play, (void), {
    Module.chatboxAudioEnded = 0;
    var pr = Module.chatboxAudio.play();
    if (pr) pr.catch(function(e) { console.warn('demo_player: play refused', e); });
});

EM_JS(void, js_audio_pause, (void), { Module.chatboxAudio.pause(); });

EM_JS(void, js_audio_seek0, (void), { Module.chatboxAudio.currentTime = 0; });

EM_JS(void, js_audio_set_volume, (int pct), {
    Module.chatboxAudio.volume = Math.max(0, Math.min(1, pct / 100));
});

EM_JS(int, js_audio_paused, (void), { return Module.chatboxAudio.paused ? 1 : 0; });

EM_JS(int, js_audio_position_ms, (void), {
    return Math.floor((Module.chatboxAudio.currentTime || 0) * 1000);
});

EM_JS(int, js_audio_duration_ms, (void), {
    var d = Module.chatboxAudio.duration;
    return isFinite(d) ? Math.floor(d * 1000) : -1;
});

EM_JS(int, js_audio_take_ended, (void), {
    var e = Module.chatboxAudioEnded;
    Module.chatboxAudioEnded = 0;
    return e;
});

/* ---- Player state -------------------------------------------------------- */

#define DP_MAX       64
#define DP_PATH_MAX  512

static struct {
    int64_t        ids[DP_MAX];
    char           paths[DP_MAX][DP_PATH_MAX];
    int            n, idx;
    player_state_t st;
    int            vol, vmax;
    int64_t        pos, dur;
    uint32_t       pos_reported_at;
    player_callbacks_t cb;
    bool           d_track, d_state, d_vol, d_pos;
} dp;

void demo_player_init(int volume_max, int volume_default)
{
    memset(&dp, 0, sizeof(dp));
    dp.idx  = -1;
    dp.st   = PLAYER_IDLE;
    dp.dur  = -1;
    dp.vmax = volume_max < 0 ? 0 : volume_max > 100 ? 100 : volume_max;
    dp.vol  = volume_default < 0 ? 0 : volume_default > dp.vmax ? dp.vmax : volume_default;
    js_audio_init();
    js_audio_set_volume(dp.vol);
}

static void dp_load(int idx, bool play)
{
    if (idx != dp.idx) dp.d_track = true;
    dp.idx = idx;
    dp.pos = 0;
    dp.dur = -1;            /* unknown until <audio> says: the UI uses the library's */
    if (!js_audio_load(dp.paths[idx], play)) play = false;
    dp.st = play ? PLAYER_PLAYING : PLAYER_PAUSED;
    dp.d_state = dp.d_pos = true;
}

static void dp_set_callbacks(const player_callbacks_t *cb)
{
    if (cb) dp.cb = *cb;
    else memset(&dp.cb, 0, sizeof(dp.cb));
}

static bool dp_play_queue(const player_track_t *t, int n, int start)
{
    if (n <= 0) return false;
    if (n > DP_MAX) n = DP_MAX;
    for (int i = 0; i < n; i++) {
        dp.ids[i] = t[i].id;
        snprintf(dp.paths[i], sizeof(dp.paths[i]), "%s", t[i].path ? t[i].path : "");
    }
    dp.n = n;
    dp.idx = -1;
    dp_load(start < 0 ? 0 : start >= n ? n - 1 : start, true);
    return true;
}

/* Space: playing ↔ paused; stopped / idle: nothing. */
static void dp_toggle(void)
{
    switch (dp.st) {
    case PLAYER_IDLE:
    case PLAYER_STOPPED: return;
    case PLAYER_PLAYING: js_audio_pause(); dp.st = PLAYER_PAUSED;  break;
    case PLAYER_PAUSED:  js_audio_play();  dp.st = PLAYER_PLAYING; break;
    }
    dp.d_state = true;
}

/* Enter on Now Playing: the current track from 0:00, playing. */
static void dp_restart(void)
{
    if (dp.st == PLAYER_IDLE) return;
    js_audio_seek0();
    js_audio_play();
    dp.pos = 0;
    dp.st = PLAYER_PLAYING;
    dp.d_state = dp.d_pos = true;
}

/* iPod rule: > 3 s in or the first track → restart; else the previous one.
 * Keeps playing/paused; stopped counts as paused at 0:00. */
static void dp_prev(void)
{
    if (dp.st == PLAYER_IDLE) return;
    if (dp.st == PLAYER_STOPPED) {
        dp.pos = 0;
        dp.st = PLAYER_PAUSED;
        dp.d_state = true;
    }
    bool play = dp.st == PLAYER_PLAYING;
    if (dp.pos > PLAYER_PREV_RESTART_MS || dp.idx == 0) {
        js_audio_seek0();
        dp.pos = 0;
        dp.d_pos = true;
        return;
    }
    dp_load(dp.idx - 1, play);
}

/* → on Now Playing: the next track (keeps playing/paused); on the last
 * one, stopped or idle: nothing, false. */
static bool dp_next(void)
{
    if (dp.st == PLAYER_IDLE || dp.st == PLAYER_STOPPED || dp.idx >= dp.n - 1)
        return false;
    dp_load(dp.idx + 1, dp.st == PLAYER_PLAYING);
    return true;
}

static int dp_volume_step(int d)
{
    int v = dp.vol + d;
    if (v < 0) v = 0;
    if (v > dp.vmax) v = dp.vmax;
    if (v != dp.vol) {
        dp.vol = v;
        js_audio_set_volume(v);
        dp.d_vol = true;
    }
    return dp.vol;
}

static player_state_t dp_state(void)     { return dp.st; }
static int64_t dp_current_id(void)       { return dp.st != PLAYER_IDLE && dp.idx >= 0 ? dp.ids[dp.idx] : 0; }
static const char *dp_current_path(void) { return dp.st != PLAYER_IDLE && dp.idx >= 0 ? dp.paths[dp.idx] : ""; }
static int dp_current_index(void)        { return dp.st != PLAYER_IDLE ? dp.idx : -1; }
static int dp_queue_len(void)            { return dp.n; }
static int64_t dp_position_ms(void)      { return dp.pos; }
static int64_t dp_duration_ms(void)      { return dp.dur; }
static int dp_volume(void)               { return dp.vol; }
static int dp_volume_max(void)           { return dp.vmax; }

const music_player_ops_t demo_player_ops = {
    .set_callbacks = dp_set_callbacks,
    .play_queue    = dp_play_queue,
    .toggle        = dp_toggle,
    .restart       = dp_restart,
    .prev          = dp_prev,
    .next          = dp_next,
    .volume_step   = dp_volume_step,
    .state         = dp_state,
    .current_id    = dp_current_id,
    .current_path  = dp_current_path,
    .current_index = dp_current_index,
    .queue_len     = dp_queue_len,
    .position_ms   = dp_position_ms,
    .duration_ms   = dp_duration_ms,
    .volume        = dp_volume,
    .volume_max    = dp_volume_max,
};

void demo_player_tick(uint32_t now_ms)
{
    if (dp.st == PLAYER_PLAYING || dp.st == PLAYER_PAUSED) {
        if (js_audio_take_ended()) {
            if (dp.idx < dp.n - 1) {
                dp_load(dp.idx + 1, dp.st == PLAYER_PLAYING);
            } else {
                dp.st  = PLAYER_STOPPED;        /* end of queue: last track, 0:00 */
                dp.pos = 0;
                js_audio_seek0();
                dp.d_state = dp.d_pos = true;
            }
        } else if (dp.st == PLAYER_PLAYING && js_audio_paused()) {
            /* The browser refused to play (no interaction yet). */
            dp.st = PLAYER_PAUSED;
            dp.d_state = true;
        }
    }

    if (dp.st == PLAYER_PLAYING || dp.st == PLAYER_PAUSED) {
        int64_t pos = js_audio_position_ms();
        int64_t dur = js_audio_duration_ms();
        if (dur != dp.dur ||
            (pos != dp.pos && now_ms - dp.pos_reported_at >= PLAYER_POS_INTERVAL_MS)) {
            dp.pos = pos;
            dp.dur = dur;
            dp.d_pos = true;
        }
    }

    void *ud = dp.cb.ud;
    if (dp.d_track && dp.cb.track_changed) { dp.d_track = false; dp.cb.track_changed(ud); }
    if (dp.d_state && dp.cb.state_changed) { dp.d_state = false; dp.cb.state_changed(ud); }
    if (dp.d_vol && dp.cb.volume_changed)  { dp.d_vol = false;   dp.cb.volume_changed(ud); }
    if (dp.d_pos && dp.cb.position_changed) {
        dp.d_pos = false;
        dp.pos_reported_at = now_ms;
        dp.cb.position_changed(ud);
    }
}
