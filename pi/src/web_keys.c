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
 * byte per key, so a UTF-8 letter (é, α, an emoji) would arrive as
 * garbage. LVGL itself takes a whole character per key, its UTF-8 bytes
 * packed little-endian into the key code (what the Pi's libinput driver
 * sends; lv_textarea_add_char unpacks it). So the driver keeps the text's
 * real bytes, and web_kb_read takes a character's lead byte together with
 * the bytes that follow it, packed into one key.
 *
 * Nothing is kept beside the driver's own buffer, so nothing can fall out
 * of step with it or cap a burst: the driver stores a text event whole
 * (and reads it all out at once) or, past its 32-byte buffer, drops it
 * whole. SDL hands over text a key, or at most 31 bytes, at a time. */
static lv_indev_read_cb_t g_sdl_kb_read = NULL;

/* Bytes in the UTF-8 sequence a lead byte starts; 0 = not a lead byte. */
static size_t utf8_len(uint8_t b)
{
    return b < 0x80 ? 1 : b < 0xC2 ? 0 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : b < 0xF5 ? 4 : 0;
}

static void web_kb_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    g_sdl_kb_read(indev, data);
    if (data->state != LV_INDEV_STATE_PRESSED) return;
    uint8_t lead = (uint8_t)data->key;       /* the driver's buffer is char */
    if (lead < 0x80) return;
    size_t n = utf8_len(lead);
    if (n == 0) {                            /* never from SDL: drop it */
        data->state = LV_INDEV_STATE_RELEASED;
        data->key = 0;
        return;
    }
    uint32_t packed = lead;
    for (size_t i = 1; i < n; i++) {
        lv_indev_data_t next = {0};
        g_sdl_kb_read(indev, &next);         /* the driver's release */
        g_sdl_kb_read(indev, &next);         /* the next byte */
        if (next.state != LV_INDEV_STATE_PRESSED) break;
        packed |= (uint32_t)(uint8_t)next.key << (8 * i);
    }
    data->key = packed;
}

/* The Greek layout: ASCII letters become their Greek ones, in place.
 * A character that doesn't fit the event's buffer is dropped with the
 * rest of the text (SDL sends one key's text per event: never in practice). */
static void text_to_greek(char *text, size_t size)
{
    char out[SDL_TEXTINPUTEVENT_TEXT_SIZE];
    size_t o = 0;
    if (size > sizeof out) size = sizeof out;
    for (const char *p = text; *p; ) {
        size_t n = utf8_len((uint8_t)*p);
        if (n == 0) n = 1;
        for (size_t i = 1; i < n; i++)
            if (!p[i]) { n = i; break; }
        const char *g = n == 1 ? greek_for(*p) : NULL;
        const char *src = g ? g : p;
        size_t len = g ? strlen(g) : n;
        if (o + len >= size) break;
        memcpy(out + o, src, len);
        o += len;
        p += n;
    }
    out[o] = '\0';
    memcpy(text, out, o + 1);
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
        if (g_kb_greek) text_to_greek(e->text.text, sizeof e->text.text);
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
