/**
 * web_keys.c — the browser's keyboard, made to type like the kiosk's.
 * See web_keys.h.
 */

#include "web_keys.h"

#include <string.h>

#include "src/drivers/sdl/lv_sdl_keyboard.h"
#include LV_SDL_INCLUDE_PATH

/* The open chat's layout is Greek (lang_xkb_layout "gr"). */
static bool g_kb_greek = false;

/* XKB "gr" (basic): the letter each US key types. */
static const char *greek_for(char c)
{
    static const char *const lower[26] = {
        "α", "β", "ψ", "δ", "ε", "φ", "γ", "η", "ι", "ξ", "κ", "λ", "μ",
        "ν", "ο", "π", ";", "ρ", "σ", "τ", "θ", "ω", "ς", "χ", "υ", "ζ",
    };
    static const char *const upper[26] = {
        "Α", "Β", "Ψ", "Δ", "Ε", "Φ", "Γ", "Η", "Ι", "Ξ", "Κ", "Λ", "Μ",
        "Ν", "Ο", "Π", ":", "Ρ", "Σ", "Τ", "Θ", "Ω", "Σ", "Χ", "Υ", "Ζ",
    };
    if (c >= 'a' && c <= 'z') return lower[c - 'a'];
    if (c >= 'A' && c <= 'Z') return upper[c - 'A'];
    return NULL;
}

/* Non-ASCII text. LVGL 9.2's SDL keyboard driver hands text to LVGL one
 * byte per key, so a UTF-8 letter (é, α, an emoji) arrives as garbage.
 * LVGL itself takes a whole character per key, its UTF-8 bytes packed
 * little-endian into the key code (what the Pi's libinput driver sends;
 * lv_textarea_add_char unpacks it). So: each non-ASCII character of an
 * SDL text event is swapped for a placeholder byte, which keeps its place
 * among the other keys, and web_kb_read swaps the placeholder back for the
 * packed character on its way out of the driver. */
/* Not an LV_KEY_* nor one of the patch's codes (0x04-0x07: Ctrl is 0x07). */
#define UTF8_TOKEN 0x0E
#define UTF8_FIFO  64

static uint32_t g_utf8_fifo[UTF8_FIFO];
static unsigned g_utf8_head, g_utf8_tail;
static lv_indev_read_cb_t g_sdl_kb_read = NULL;

static void utf8_push(const char *s, size_t n)
{
    if (g_utf8_head - g_utf8_tail >= UTF8_FIFO) return;
    uint32_t packed = 0;
    for (size_t i = 0; i < n && i < 4; i++) packed |= (uint32_t)(uint8_t)s[i] << (8 * i);
    g_utf8_fifo[g_utf8_head++ % UTF8_FIFO] = packed;
}

static size_t utf8_len(uint8_t b)
{
    return b < 0x80 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : 4;
}

/* In place: the result is never longer (one byte per character). */
static void text_to_tokens(char *text)
{
    char *out = text;
    for (const char *p = text; *p; ) {
        size_t n = utf8_len((uint8_t)*p);
        for (size_t i = 1; i < n; i++)
            if (!p[i]) { n = i; break; }
        const char *g = (n == 1 && g_kb_greek) ? greek_for(*p) : NULL;
        if (g) {
            utf8_push(g, strlen(g));
            *out++ = UTF8_TOKEN;
        } else if (n == 1) {
            *out++ = *p;
        } else {
            utf8_push(p, n);
            *out++ = UTF8_TOKEN;
        }
        p += n;
    }
    *out = '\0';
}

static void web_kb_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    g_sdl_kb_read(indev, data);
    if (data->state == LV_INDEV_STATE_PRESSED && data->key == UTF8_TOKEN) {
        data->key = g_utf8_tail != g_utf8_head ? g_utf8_fifo[g_utf8_tail++ % UTF8_FIFO] : 0;
    }
}

/* Rewrite F2 and \ into the Menu key, which the patched SDL keyboard driver
 * turns into 0x04 (the Windows key, which browsers won't hand over), and
 * drop the "\" text a backslash would also type. Filters run before an
 * event is queued and may change it. */
static int web_event_filter(void *userdata, SDL_Event *e)
{
    (void)userdata;
    switch (e->type) {
    case SDL_KEYDOWN:
    case SDL_KEYUP:
        if (e->key.keysym.sym == SDLK_F2 || e->key.keysym.sym == SDLK_BACKSLASH)
            e->key.keysym.sym = SDLK_MENU;
        break;
    case SDL_TEXTINPUT:
        if (strcmp(e->text.text, "\\") == 0) return 0;
        text_to_tokens(e->text.text);
        break;
    default:
        break;
    }
    return 1;
}

void web_keys_attach(lv_indev_t *sdl_keyboard)
{
    g_sdl_kb_read = lv_indev_get_read_cb(sdl_keyboard);
    lv_indev_set_read_cb(sdl_keyboard, web_kb_read);
    SDL_SetEventFilter(web_event_filter, NULL);
}

void web_keys_set_layout(const char *xkb_layout)
{
    g_kb_greek = xkb_layout && strcmp(xkb_layout, "gr") == 0;
}
