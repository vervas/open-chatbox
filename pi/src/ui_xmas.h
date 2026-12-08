/**
 * ui_xmas.h — The Christmas look of Home (the app switcher).
 *
 * On from 1 to 24 December (local time), every year, and at no other time.
 * The kiosk runs for months, so switcher_open() asks again each time:
 * ui_xmas_open() builds the ornaments if the window is on and tears them all
 * down (objects, pixels, timer) if it is not, which leaves Home exactly as it
 * is without this module. A switcher left open across midnight keeps its look
 * until it is next opened.
 *
 * The ornaments:
 *   - page colour #CFDEEC, a white snow cap with an ink outline on every
 *     tile (a child of the tile, behind the "Now" tag, so it moves with every
 *     tile animation; hidden for the zoom), a snow drift along the bottom, a
 *     string of lights over "Hi there!" and the clock (in front of both), two
 *     candy canes in the drift, the focused tile's offset shadow in red;
 *   - snowflakes and dots that fall behind everything but the page colour: one
 *     lv_timer, running only while the switcher is open.
 *
 * Pictures: there are no image files. The ornaments are drawn once, when the
 * look turns on, by a small anti-aliased scanline rasteriser in ui_xmas.c
 * from the mockup's own path data into ARGB8888 buffers (malloc'd, outside
 * LVGL's heap, wrapped in lv_image_dsc_t like ui_music.c's hatch and
 * ui_photo_img). The lights are redrawn only when the labels' geometry changed.
 */

#ifndef CHATBOX_UI_XMAS_H
#define CHATBOX_UI_XMAS_H

#include <stdbool.h>
#include <time.h>
#include "lvgl.h"

#define UI_XMAS_MAX_TILES 4

/* 1..24 December. Pure. */
bool ui_xmas_active_on(const struct tm *tm);

/* ui_xmas_active_on() for the clock now. The test override wins, then
 * $CHATBOX_XMAS (1 = on whatever the date, 0 = off whatever the date). */
bool ui_xmas_active_now(void);

/* What the switcher hands over: its widgets, built once. */
typedef struct {
    lv_obj_t *root, *hello, *clock;
    int       count;
    lv_obj_t *tile[UI_XMAS_MAX_TILES];
    lv_obj_t *tag[UI_XMAS_MAX_TILES];     /* the "Now" tags: the cap goes behind them */
} ui_xmas_scene_t;

/* Decide for this opening: on → build what is missing, show it, start the
 * snow; off → remove everything. Returns whether the look is on. Call it
 * before the tiles' marks are applied. */
bool ui_xmas_open(const ui_xmas_scene_t *sc);

/* Stop the snow (the switcher closed). The ornaments stay for the next open. */
void ui_xmas_close(void);

/* The display is locked or off (display_sleep.c tells us): the snow timer is
 * paused, so nothing moves or redraws under the lock screen; false resumes it
 * where it was. A timer created while paused starts paused. */
void ui_xmas_set_paused(bool paused);

/* The look is on (as of the last ui_xmas_open). */
bool ui_xmas_on(void);

/* The focused tile's shadow wears red instead of ink. Call after ui_sticker. */
void ui_xmas_focus_shadow(lv_obj_t *tile, bool focused);

/* Hide / show the snow caps (the zoom grows a tile over the screen). */
void ui_xmas_hide_caps(bool hide);

/* The switcher's root is being deleted: forget the objects, free the pixels. */
void ui_xmas_destroy(void);

#ifdef CHATBOX_TESTING
/* 0 = the real date, 1 = forced on, 2 = forced off. Tests start with 2. */
void ui_xmas_test_override(int mode);
bool ui_xmas_test_snow_running(void);
int  ui_xmas_test_snow_count(void);
bool ui_xmas_test_snow_pos(int i, int *x, int *y);
bool ui_xmas_test_has_ornaments(void);       /* any object or buffer alive */
lv_obj_t *ui_xmas_test_cap(int tile);
bool ui_xmas_test_scratch_held(void);        /* rasteriser scratch memory allocated */
bool ui_xmas_test_snow_paused(void);
bool ui_xmas_test_lights_rows(int *first, int *last, int *h);   /* occupied rows of the lights image */
int  ui_xmas_test_lights_builds(void);
#endif

#endif /* CHATBOX_UI_XMAS_H */
