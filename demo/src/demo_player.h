/**
 * demo_player.h — the demo's player (demo_player.c): player.h semantics
 * over the browser's <audio> element. Emscripten only; demo/ only, never
 * part of the firmware (demo/firmware.patch wires it into main.c).
 */

#ifndef CHATBOX_DEMO_PLAYER_H
#define CHATBOX_DEMO_PLAYER_H

#include <stdint.h>

#include "ui_music.h"

/* Volume cap and start volume, 0..100 (music_volume_max / _default). */
void demo_player_init(int volume_max, int volume_default);

/* Ended / refused playback, position, and the callbacks. From an lv_timer. */
void demo_player_tick(uint32_t now_ms);

extern const music_player_ops_t demo_player_ops;

#endif /* CHATBOX_DEMO_PLAYER_H */
