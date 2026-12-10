# The online demo

[vervas.github.io/open-chatbox](https://vervas.github.io/open-chatbox/): the firmware's browser build ([docs/web.md](../docs/web.md)) with the outside world made up. Pretend family (Mom, Dad, Γιαγιά, Mamie), canned conversations and answers, a photo from Dad, three short albums. Nothing typed leaves the page.

**None of this is in the firmware.** The Pages workflow ([.github/workflows/pages.yml](../.github/workflows/pages.yml)) runs `demo/build.sh`, which copies `pi/` to a scratch directory, adds `demo/src` and applies `firmware.patch` there, then runs the firmware's own `pi/web/build.sh` on the copy. The repository is never changed. On a pull request the workflow only builds the demo, so a firmware change that breaks the patch shows up there; on `main` it also publishes it.

| File | What it is |
|---|---|
| `src/matrix_http_mock.c` | The homeserver, in the page: implements `pi/src/matrix_http.h`, so everything above it (the dispatcher, the outbox and its retries, `/sync`, the chat UI) is the real firmware. Answers whoami, `/sync`, sends (echoed, then the contact replies after a moment) and the media download of Dad's photo. The page's Wi-Fi switch (`demo_set_online`) makes every request fail as a transport error |
| `src/demo_player.{c,h}` | The music player: `player.h` semantics over the browser's `<audio>` |
| `firmware.patch` | The wiring, against `pi/CMakeLists.txt` and `pi/src/main.c`: the mock instead of `matrix_http_fetch.c`, the real library reader over Emscripten's SQLite port instead of the stub, the demo player in `main.c` |
| `chatbox.conf`, `faces/`, `media/`, `music/` | Packed into the page: the config (read by the real `config.c`), faces, the photo, the songs (indexed at build time by the real `chatbox-indexer`) |
| `shell.html` | The page around the canvas: intro, Wi-Fi switch, keys, credits |
| `make_art.py` | Draws the faces, covers and photo (Pillow); outputs are checked in |
| `CREDITS.md` | Music (Kevin MacLeod, CC BY 3.0) and art |

## Build it yourself

Needs emsdk (`emcmake` on `PATH`), a C compiler, SQLite (library and `sqlite3`) and `ffprobe`. In the `web` container:

```bash
docker-compose run --rm web bash -c \
  'apt-get update && apt-get install -y --no-install-recommends ffmpeg sqlite3 libsqlite3-dev \
   && demo/build.sh demo-out'
python3 -m http.server 8080 --directory demo-out
```

## When the patch stops applying

A firmware change touching the patched lines of `pi/CMakeLists.txt` or `pi/src/main.c` breaks the workflow's build on its pull request. Refresh the patch on that branch: apply it with `git apply --3way demo/firmware.patch`, fix the conflict, `git diff -- pi/CMakeLists.txt pi/src/main.c > demo/firmware.patch`, then `git checkout -- pi/CMakeLists.txt pi/src/main.c`.
