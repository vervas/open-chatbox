/**
 * web_keys.h — the browser's keyboard, made to type like the kiosk's
 * (the browser build, CHATBOX_WEB: Emscripten's SDL2; docs/web.md).
 *
 *   - Browsers keep the Windows key, so F2 and \ stand in for it: both
 *     become the Menu key, which the patched SDL driver turns into 0x04
 *     (emoji panel in chat, Now Playing in music).
 *   - Ctrl (the next typing language) works as on the kiosk: the patched
 *     SDL driver maps it to 0x07.
 *   - Non-ASCII text (é, α, an emoji) reaches LVGL as one whole character
 *     per key, as on the Pi; LVGL 9.2's SDL driver would split it in bytes.
 *   - The Greek layout ("gr", lang.h) maps letters as the Pi's XKB layout
 *     swap does; the browser types with the OS layout otherwise.
 */

#ifndef CHATBOX_WEB_KEYS_H
#define CHATBOX_WEB_KEYS_H

#include "lvgl.h"

/* Wrap the SDL keyboard's read callback and install the SDL event filter.
 * Call before shell_attach_keyboard (the shell hooks the read callback). */
void web_keys_attach(lv_indev_t *sdl_keyboard);

/* The open chat's XKB layout (lang_xkb_layout); NULL = the OS layout. */
void web_keys_set_layout(const char *xkb_layout);

#endif /* CHATBOX_WEB_KEYS_H */
