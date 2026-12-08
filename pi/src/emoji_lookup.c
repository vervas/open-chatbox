/**
 * emoji_lookup.c — which code point draws as a Twemoji PNG (see emoji_lookup.h)
 */

#include "emoji_lookup.h"

#include <stdio.h>
#include <unistd.h>

/*
 * The bare single-code-point files below U+2600 in assets/emoji are:
 *   a9 ae (© ®: named without padding, and %04x asks for 00a9, so they are
 *   never found — good: © and ® in text stay text), 203c 2049 (‼ ⁉),
 *   2122 2139 (™ ℹ), 2194–2199 21a9 21aa (arrows), 231a 231b 2328 23cf
 *   23e9–23f3 23f8–23fa (⌚ ⌛ ⌨ ⏏ ⏩ … ⏳ ⏸ ⏹ ⏺), 24c2 (Ⓜ),
 *   25aa 25ab 25b6 25c0 25fb–25fe (▪ ▫ ▶ ◀ ◻ ◼ ◽ ◾).
 * (Keycaps 0023/002a/0030–0039 only exist as sequences, e.g. 0031-20e3.)
 *
 * So the boundary is U+203C ‼. Everything under it stays text and never
 * costs a file lookup: ASCII, Latin-1, Latin Extended, Greek, Cyrillic and
 * the punctuation people type (‘ ’ “ ” – — … all sit in U+2010–U+2026).
 * Between U+203C and U+2600 only the blocks that hold a file are let
 * through, so the rest of the text font's range (€ U+20AC, ‰ …) and other
 * symbols skip the lookup too. ™ is excluded on purpose: it is a text
 * mark, not a picture.
 */
bool emoji_cp_may_be_emoji(uint32_t cp)
{
    if (cp >= 0x2600) return true;              /* Misc Symbols and up */
    if (cp < 0x203C)  return false;             /* all ordinary text */
    if (cp == 0x203C || cp == 0x2049) return true;          /* ‼ ⁉ */
    if (cp >= 0x2139 && cp <= 0x21FF) return true;  /* ℹ, arrows (not ™) */
    return cp >= 0x2300;                        /* ⌚ … ⏺, Ⓜ, ▪ … ◾ */
}

const char *emoji_file_path(const char *dir, uint32_t cp, char *buf, size_t n)
{
    if (!dir || !buf || n == 0 || !emoji_cp_may_be_emoji(cp)) return NULL;

    int len = snprintf(buf, n, "%s/%04x.png", dir, (unsigned)cp);
    if (len < 0 || (size_t)len >= n) return NULL;

    return access(buf, F_OK) == 0 ? buf : NULL;
}
