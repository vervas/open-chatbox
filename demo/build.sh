#!/bin/bash
# demo/build.sh OUT — build the public demo (demo/README.md) into OUT: the
# browser build of the firmware (docs/web.md) on a patched copy of the
# tree, with pretend contacts and music. The repository itself is never
# changed. The Pages workflow (.github/workflows/pages.yml) runs it; to run
# it yourself you need emsdk (emcmake on PATH), a C compiler, SQLite (the
# library and the sqlite3 tool) and ffprobe/ffmpeg.
#
#   1. copy pi/ to a scratch directory (outside the repository, so that
#      git apply there doesn't take this repository for the copy's), add
#      demo/src (the in-page homeserver, the <audio> player) and apply
#      demo/firmware.patch;
#   2. build the real chatbox-indexer natively and index demo/music into a
#      library.db whose track paths are /music/..., where the browser
#      will find the songs;
#   3. pi/web/build.sh on the copy with demo/shell.html, the emoji panel's
#      emoji only, and the demo's files packed:
#        /web/chatbox.conf, /web/avatars/*.png   demo/chatbox.conf, demo/faces
#        /music/..., /library/library.db + art   the songs and their library
#        /demo/media/boat.png                    the photo Dad sends
#   4. OUT: index.html, .js, .wasm, .data, CREDITS.md, .nojekyll.
set -euo pipefail

DEMO=$(cd "$(dirname "$0")" && pwd)
ROOT=$(dirname "$DEMO")
OUT=${1:?usage: demo/build.sh OUT_DIR}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
WORK=${DEMO_WORK:-${TMPDIR:-/tmp}/chatbox-demo}
JOBS=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
CC=${CC_NATIVE:-cc}

for tool in emcmake "$CC" sqlite3 ffprobe; do
    command -v "$tool" >/dev/null || { echo "demo/build.sh: $tool not found" >&2; exit 1; }
done

# lib/lvgl must be as committed (as for deploy-to-pi.sh): the copy below
# has no git, so an old in-place keyboard patch there would stop the build.
if git -C "$ROOT/pi/lib/lvgl" rev-parse --git-dir >/dev/null 2>&1 \
   && ! git -C "$ROOT/pi/lib/lvgl" diff --quiet HEAD; then
    echo "demo/build.sh: pi/lib/lvgl has local changes; reset it: git -C pi/lib/lvgl checkout -- ." >&2
    exit 1
fi

echo "== patched copy of the firmware in $WORK"
rm -rf "$WORK"
mkdir -p "$WORK"
tar -C "$ROOT" --exclude='pi/build*' -cf - pi | tar -C "$WORK" -xf -
# The submodules' .git files point into this repository's .git: gone in the
# copy, which is plain files. The configure then takes lib/lvgl as it is and
# patches its own copy of LVGL (docs/development.md#the-lvgl-patch).
rm -f "$WORK"/pi/lib/*/.git
cp "$DEMO"/src/* "$WORK/pi/src/"
# The copy is plain files: GIT_CEILING_DIRECTORIES keeps git from taking a
# repository around $WORK (DEMO_WORK or TMPDIR inside one) for the copy's;
# it would then skip every file as outside it and report success.
GIT_CEILING_DIRECTORIES=$(dirname "$WORK") \
    git -C "$WORK" apply --whitespace=nowarn "$DEMO/firmware.patch"

echo "== library: the real indexer over demo/music"
STAGE=$WORK/pack
mkdir -p "$STAGE/web/avatars" "$STAGE/library" "$STAGE/demo/media"
P=$WORK/pi
"$CC" -O2 -std=gnu11 -o "$WORK/chatbox-indexer" \
    "$P"/src/indexer_main.c "$P"/src/indexer_scan.c "$P"/src/indexer_probe.c \
    "$P"/src/indexer_watch.c "$P"/src/config.c "$P"/src/lang.c "$P"/lib/cJSON/cJSON.c \
    -I"$P"/src -I"$P"/lib/cJSON -lsqlite3 -lm
cp -R "$DEMO/music" "$STAGE/music"
"$WORK/chatbox-indexer" --once --music-dir "$STAGE/music" \
    --db "$STAGE/library/library.db" --art-dir "$STAGE/library/art"
# Read-only in the browser, at /music: fold the WAL back into the file and
# move the track paths there.
sqlite3 "$STAGE/library/library.db" "
    PRAGMA journal_mode=DELETE;
    UPDATE track SET path = '/music' || substr(path, length('$STAGE/music') + 1);" >/dev/null
rm -f "$STAGE/library/library.db-wal" "$STAGE/library/library.db-shm"
echo "   $(sqlite3 "$STAGE/library/library.db" \
    'SELECT (SELECT count(*) FROM album) || " albums, " || (SELECT count(*) FROM track) || " tracks"')"

cp "$DEMO/chatbox.conf" "$STAGE/web/"
cp "$DEMO"/faces/*.png "$STAGE/web/avatars/"
cp "$DEMO"/media/*.png "$STAGE/demo/media/"

echo "== the browser build, patched"
"$P/web/build.sh" --build "$WORK/build" --shell "$DEMO/shell.html" \
    --emoji picker --pack "$STAGE"

cp "$WORK"/build/out/index.* "$OUT/"
cp "$DEMO/CREDITS.md" "$OUT/"
touch "$OUT/.nojekyll"
echo "== demo: $(du -sh "$OUT" | cut -f1) in $OUT"
ls -la "$OUT"
