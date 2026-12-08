/**
 * test_emoji.c — which code points draw as a Twemoji PNG (emoji_lookup.c)
 *
 * Usage: test_emoji [emoji_dir]   (default: the repo's src/assets/emoji;
 * exit 1 on failure)
 */

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "emoji_lookup.h"

#ifndef EMOJI_ASSETS_DIR
#define EMOJI_ASSETS_DIR "src/assets/emoji"
#endif

static int g_tests = 0;
static int g_failures = 0;
static const char *g_dir = EMOJI_ASSETS_DIR;

#define EXPECT(cond, ...) do { \
    g_tests++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d] ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); \
        g_failures++; \
    } \
} while (0)

static int found(uint32_t cp)
{
    char buf[512];
    return emoji_file_path(g_dir, cp, buf, sizeof(buf)) != NULL;
}

/* Emoji below U+2600 that used to draw as a box */
static void test_low_emoji_found(void)
{
    static const uint32_t cps[] = {
        0x203C, 0x2049, 0x2139, 0x2194, 0x21AA, 0x231A, 0x231B, 0x23E9,
        0x23F3, 0x24C2, 0x25B6, 0x25C0, 0x25FE,
    };
    for (size_t i = 0; i < sizeof(cps) / sizeof(cps[0]); i++)
        EXPECT(found(cps[i]), "U+%04X should draw as emoji", (unsigned)cps[i]);

    /* the path is the file's */
    char buf[512], want[512];
    snprintf(want, sizeof(want), "%s/23f3.png", g_dir);
    const char *p = emoji_file_path(g_dir, 0x23F3, buf, sizeof(buf));
    EXPECT(p && strcmp(p, want) == 0, "path for U+23F3: got %s", p ? p : "NULL");

    /* above U+2600 still works */
    EXPECT(found(0x2600), "U+2600");
    EXPECT(found(0x1F600), "U+1F600");
}

/* Text never reaches the file lookup (range check alone says no) */
static void test_text_stays_text(void)
{
    static const uint32_t cps[] = {
        'a', 'Z', '0', '#', '*', ' ',
        0x00A9, 0x00AE,                     /* © ® */
        0x00E9, 0x00FC, 0x0153,             /* é ü œ */
        0x03A9, 0x03AC, 0x03C9,             /* Ω ά ω */
        0x0416, 0x044F,                     /* Ж я */
        0x2013, 0x2014, 0x2018, 0x2019,     /* – — ‘ ’ */
        0x201C, 0x201D, 0x2026, 0x2030,     /* “ ” … ‰ */
        0x20AC, 0x2122,                     /* € ™ */
    };
    for (size_t i = 0; i < sizeof(cps) / sizeof(cps[0]); i++) {
        EXPECT(!emoji_cp_may_be_emoji(cps[i]),
               "U+%04X must not reach the file lookup", (unsigned)cps[i]);
        EXPECT(!found(cps[i]), "U+%04X must stay text", (unsigned)cps[i]);
    }
    /* every code point below the boundary */
    int leaked = 0;
    for (uint32_t cp = 0; cp < 0x203C; cp++)
        if (emoji_cp_may_be_emoji(cp)) leaked++;
    EXPECT(leaked == 0, "%d code points below U+203C pass the range check", leaked);
}

/* In range but no file: NULL */
static void test_missing_file(void)
{
    EXPECT(!found(0x2300), "U+2300 has no file");
    EXPECT(!found(0x2500), "U+2500 has no file");
    EXPECT(!found(0x1F4FE), "U+1F4FE has no file");
    EXPECT(!found(0x10FFFF), "U+10FFFF has no file");
    char buf[512];
    EXPECT(!emoji_file_path("/nonexistent", 0x23F3, buf, sizeof(buf)), "bad dir");
    EXPECT(!emoji_file_path(NULL, 0x23F3, buf, sizeof(buf)), "NULL dir");
    EXPECT(!emoji_file_path(g_dir, 0x23F3, buf, 8), "truncated path");
}

/* Every bare single-code-point png at or above the boundary is reachable
 * (™ 2122 and the unpadded a9/ae are the deliberate exceptions) */
static void test_every_file_reachable(void)
{
    DIR *d = opendir(g_dir);
    EXPECT(d != NULL, "open %s", g_dir);
    if (!d) return;

    int checked = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        const char *name = e->d_name;
        size_t len = strlen(name);
        if (len < 5 || strcmp(name + len - 4, ".png") != 0) continue;
        if (strspn(name, "0123456789abcdef") != len - 4) continue; /* sequences */
        uint32_t cp = (uint32_t)strtoul(name, NULL, 16);
        if (cp < 0x203C || cp == 0x2122) continue;
        checked++;
        EXPECT(found(cp), "%s is not reachable", name);
    }
    closedir(d);
    EXPECT(checked > 1000, "only %d single-code-point files checked", checked);
    printf("  %d single-code-point emoji files reachable\n", checked);
}

int main(int argc, char **argv)
{
    if (argc > 1) g_dir = argv[1];

    test_low_emoji_found();
    test_text_stays_text();
    test_missing_file();
    test_every_file_reachable();

    printf("test_emoji: %d tests, %d failures\n", g_tests, g_failures);
    return g_failures ? 1 : 0;
}
