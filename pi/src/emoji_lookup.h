/**
 * emoji_lookup.h — which code point draws as a Twemoji PNG (pure C, no LVGL)
 *
 * emoji_font.c's imgfont callback asks this for every glyph it draws, so the
 * range check runs before the file lookup and plain text never reaches it.
 */

#ifndef EMOJI_LOOKUP_H
#define EMOJI_LOOKUP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Cheap range check: false for every code point that must stay text (no
 * emoji file is looked up), true where a `<hex>.png` may exist. */
bool emoji_cp_may_be_emoji(uint32_t cp);

/* "{dir}/{cp as %04x}.png" in buf when the range check passes and the file
 * exists; NULL otherwise (buf is then unspecified). */
const char *emoji_file_path(const char *dir, uint32_t cp, char *buf, size_t n);

#endif
