/**
 * lang.h — per-contact typing language (keyboard layout + accent combo)
 *
 * A contact can carry a list of languages (contact.N.lang = fr,en; one
 * name works too). The chat opens in the first; PgUp / PgDn in the text box
 * step through the list (ui_chat.c). The active language loads its XKB
 * layout on the Pi keyboard (Greek letters for gr; fr and en keep the
 * default US QWERTY) and turns on its accent combo in the chat textarea:
 * type ` then a vowel and the pair becomes the accented letter (Greek:
 * ` α -> ά, French: ` e -> é). Two ` give the grave accent (French:
 * `` e -> è), on all five vowels. The ` shows as soon as it is typed; any
 * other key leaves it as a plain `. English has no combo.
 *
 * Pure logic, no LVGL: ui_chat.c applies the combo and draws the language
 * sticker, main.c swaps the layout.
 */

#ifndef CHATBOX_LANG_H
#define CHATBOX_LANG_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    LANG_NONE = 0,      /* default keyboard, no accent combo */
    LANG_GREEK,
    LANG_FRENCH,
    LANG_ENGLISH,       /* default keyboard, no accent combo, but named */
    LANG_COUNT
} chat_lang_t;

/* A contact's languages, in config order (the first is the one its chat
 * opens with). Each language at most once, so LANG_COUNT - 1 is enough. */
#define LANG_LIST_MAX (LANG_COUNT - 1)

typedef struct {
    chat_lang_t lang[LANG_LIST_MAX];
    int         n;      /* 0: no language (default keyboard, no combo) */
} lang_list_t;

/* The key typed ahead of a vowel to accent it. */
#define LANG_ACCENT_KEY '`'

/* "gr" / "el" / "greek" -> LANG_GREEK, "fr" / "french" -> LANG_FRENCH,
 * "en" / "english" -> LANG_ENGLISH, "" / "none" -> LANG_NONE
 * (case-insensitive). Returns -1 for anything else so the config parser can
 * warn. */
int lang_from_name(const char *name);

/* Config name ("gr", "fr", "en", "none"). */
const char *lang_name(chat_lang_t lang);

/* What the language sticker in the chat's input bar says: "ΕΛ", "FR", "EN"
 * (UTF-8, in font_title's Latin + Greek). "" for LANG_NONE. */
const char *lang_label(chat_lang_t lang);

/* The language's flag in the emoji set (pi/src/assets/emoji, without
 * ".png"): Greece, France, the United Kingdom. NULL for LANG_NONE. */
const char *lang_flag_asset(chat_lang_t lang);

/**
 * Parse a contact.N.lang value: a comma list of names ("fr,en", "gr", " gr ,
 * en "). Names are lang_from_name's; "none" and repeats are skipped, so
 * "none" or "" give an empty list. Returns how many names were not
 * languages; the first of them goes into `bad` (bad_len bytes, may be NULL)
 * for the warning. The rest of the list is still used.
 */
int lang_list_parse(const char *value, lang_list_t *out, char *bad, size_t bad_len);

/* The language at `idx` of `list` (LANG_NONE for an empty list or an index
 * out of range). */
chat_lang_t lang_list_at(const lang_list_t *list, int idx);

/* PgUp / PgDn: the index `delta` steps from `idx` in a list of `n`,
 * wrapping round. 0 when n <= 0. */
int lang_list_step(int n, int idx, int delta);

/* XKB layout to load while this language's chat is open ("gr"), or NULL
 * to use the default keymap (LV_LIBINPUT_XKB_KEY_MAP). */
const char *lang_xkb_layout(chat_lang_t lang);

/**
 * The accent combo, for a textarea's insert hook. `text` is the current
 * text, `cursor` the cursor position in characters, `inserted` the UTF-8
 * about to be inserted at the cursor. If the character before the cursor is
 * LANG_ACCENT_KEY and `inserted` is one vowel the language accents, returns
 * the accented letter and sets *ticks to how many ` before the cursor it
 * used (2 for a grave from ``, else 1): the caller deletes those and inserts
 * the letter instead. Otherwise NULL (insert as typed; *ticks untouched).
 */
const char *lang_accent_combo(chat_lang_t lang, const char *text,
                              uint32_t cursor, const char *inserted,
                              uint32_t *ticks);

#endif /* CHATBOX_LANG_H */
