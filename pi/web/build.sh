#!/bin/bash
# pi/web/build.sh — the browser build (docs/web.md): the kiosk firmware
# compiled to WebAssembly with Emscripten. Run it where emcc is (the `web`
# docker-compose service: `make web` on the host does that).
#
#   1. stage what index.data packs (→ / in the browser's file system):
#        /web/emoji/*.png          the emoji (all of them, or the picker's)
#        /web/avatars/default.png  the face of a contact without one
#        + every file of each --pack DIR, at the same path under /
#   2. configure pi/ with emcmake (CHATBOX_BACKEND becomes WEB) and build
#      chatbox → $BUILD/out: index.html, index.js, index.wasm, index.data.
#
# The output holds no config: put a chatbox.conf (and avatars/<name>.png)
# next to index.html where you serve it.
#
# Options:
#   --build DIR       build directory (default pi/build-web)
#   --shell FILE      the page around the canvas (default pi/web/shell.html)
#   --emoji SET       all (default) or picker: only the emoji panel's
#   --pack DIR        also pack DIR's files (repeatable)
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
PI=$ROOT/pi
BUILD=$PI/build-web
SHELL_FILE=$PI/web/shell.html
EMOJI=all
PACK=()
JOBS=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)

while [ $# -gt 0 ]; do
    case "$1" in
        --build) BUILD=$(cd "$(dirname "$2")" && pwd)/$(basename "$2"); shift 2 ;;
        --shell) SHELL_FILE=$(cd "$(dirname "$2")" && pwd)/$(basename "$2"); shift 2 ;;
        --emoji) EMOJI=$2; shift 2 ;;
        --pack)  PACK+=("$(cd "$2" && pwd)"); shift 2 ;;
        *) echo "build.sh: unknown option $1" >&2; exit 2 ;;
    esac
done
case "$EMOJI" in all|picker) ;; *) echo "build.sh: --emoji all|picker" >&2; exit 2 ;; esac
command -v emcmake >/dev/null || { echo "build.sh: no emcmake (run it in the web container: make web)" >&2; exit 1; }

STAGE=$BUILD/stage
OUT=$BUILD/out

echo "== stage"
rm -rf "$STAGE"
mkdir -p "$STAGE/web/emoji" "$STAGE/web/avatars"
if [ "$EMOJI" = all ]; then
    cp "$PI"/src/assets/emoji/*.png "$STAGE/web/emoji/"
else
    grep -o '"[0-9a-f]\{4,5\}"' "$PI/src/emoji_pages.inc" | tr -d '"' | sort -u |
        while read -r cp; do cp "$PI/src/assets/emoji/$cp.png" "$STAGE/web/emoji/"; done
    cp "$PI"/src/assets/emoji/button-*.png "$STAGE/web/emoji/"   # the chat's emoji button
    # The typing languages' flag stickers (lang.c's lang_flag_asset)
    grep -o '"1f1[0-9a-f][0-9a-f]-1f1[0-9a-f][0-9a-f]"' "$PI/src/lang.c" | tr -d '"' | sort -u |
        while read -r f; do cp "$PI/src/assets/emoji/$f.png" "$STAGE/web/emoji/"; done
fi
cp "$PI/web/avatars/default.png" "$STAGE/web/avatars/"
for dir in "${PACK[@]+"${PACK[@]}"}"; do
    cp -R "$dir"/. "$STAGE"/
done

echo "== chatbox (Emscripten)"
emcmake cmake -S "$PI" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release \
    -DCHATBOX_WEB_STAGE="$STAGE" -DCHATBOX_WEB_SHELL="$SHELL_FILE" >/dev/null
rm -f "$OUT"/index.*       # the packed files aren't link dependencies: relink
cmake --build "$BUILD" -j"$JOBS" --target chatbox

echo "== done: $(du -sh "$OUT" | cut -f1) in ${OUT#"$ROOT"/}"
ls -la "$OUT"
