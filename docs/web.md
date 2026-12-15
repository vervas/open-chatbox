# The browser build

The kiosk firmware compiled to WebAssembly: the same shell, chat, Photos and Music code as on the Pi, in a browser tab, talking to your Matrix homeserver. It is a real client: whoami, the initial `/sync` seeding the timelines, incremental syncs every 3 s, the send outbox with its retries, photos saved from the chats. Configure it with the same `chatbox.conf` as the kiosk, served next to the page.

The [online demo](https://vervas.github.io/open-chatbox/) is something else: this build with the network and the music player replaced by fakes, made by a patch outside the firmware ([demo/](../demo/README.md)).

## Build

```bash
make web          # in the `web` docker-compose service (Emscripten) → pi/build-web/out
make web-serve    # http://localhost:8080 (WEB_PORT=… for another port)
```

`pi/build-web/out` is a static folder: `index.html`, `index.js`, `index.wasm` and `index.data` (the emoji and a default face). It holds **no config**. Without Docker, with [emsdk](https://emscripten.org/docs/getting_started/downloads.html) activated: `pi/web/build.sh` (`--help` is its header: `--emoji picker` packs only the emoji panel's set, `--pack DIR` adds files, `--shell FILE` another page).

## Configure: `chatbox.conf` next to `index.html`

At start the page fetches `chatbox.conf` from its own folder, and `avatars/<name>.png` for each `contact.N.avatar` (optional: without one the contact gets the default face; an `avatars/default.png` there replaces that). The format is the kiosk's ([configuration.md](configuration.md)); the template is [pi/web/chatbox.conf.example](../pi/web/chatbox.conf.example):

```ini
homeserver_url = https://matrix.example.org
access_token = <a token of its own, see below>

[contacts]
contact.1.name = Mum
contact.1.room_id = !AbCdEfGhIjKlMnOp:matrix.example.org
contact.1.avatar = mum
```

The folder you serve:

```
index.html  index.js  index.wasm  index.data
chatbox.conf            # yours
avatars/mum.png         # optional, 128×128 (make avatar IN=… OUT=…)
```

**The access token is readable by anyone who can load the page.** Serve the folder only where only you can reach it (your machine, a private network), never on a public host, and revoke the token if it leaks (log that device out).

Music keys are ignored: the browser build has no player and no library, so Music shows "No music yet". Photos sent in the chats are saved in the tab's memory (`photos_dir`) and shown in Photos until the tab is closed.

## Which Matrix account

The browser needs an access token of its own, never a copy of the Pi's:

- **A second login of the kiosk's account**: a new device with its own token. Messages from the Pi and the browser both show as "mine". Revoking it is logging that device out.
- **A separate account**, joined to the contacts' rooms: the Pi's messages then show on the left, like a contact's.

Get a token with a password login (the response has `access_token`), and make sure the account is **joined** to each contact's room: chatbox never accepts invites ([homeserver.md](homeserver.md#getting-an-access-token)).

```bash
curl -sS -X POST https://matrix.example.org/_matrix/client/v3/login \
  -H 'Content-Type: application/json' \
  -d '{"type":"m.login.password","identifier":{"type":"m.id.user","user":"kiosk"},
       "password":"…","initial_device_display_name":"chatbox web"}'
```

## CORS

The page and the homeserver are different origins, so the browser checks CORS. Every request carries `Authorization`, so each is preflighted (`OPTIONS`); sends are `PUT`. Synapse sends the needed headers for the whole client API (Element Web depends on them); a reverse proxy in front must pass them through. To check:

```bash
curl -si -X OPTIONS https://matrix.example.org/_matrix/client/v3/sync \
  -H 'Origin: http://localhost:8080' -H 'Access-Control-Request-Method: PUT' \
  -H 'Access-Control-Request-Headers: authorization, content-type' | grep -i '^access-control'
```

A request the browser refuses reaches the dispatcher as "no answer", a transport error: sync retries every poll, a send stays in the outbox and turns red. The browser console says why. A page on `https://` can only call an `https://` homeserver.

## Keys

As on the kiosk ([player-spec.md](player-spec.md) §8), except that browsers keep the Windows key: **F2** or **`\`** stand in for it (emoji panel). In a Greek contact's chat letters type Greek, as the Pi's XKB layout swap does. The key-hint bar is on by default here (`-DCHATBOX_KEY_HINTS=OFF` to leave it out).

## How it fits in the firmware

Configured with Emscripten, `pi/CMakeLists.txt` sets `CHATBOX_BACKEND=WEB`: the SDL backend on Emscripten's SDL2 port, libjpeg and libpng from Emscripten's ports, `chatbox` linked as `index.html`, no tests. Three switches in the C code (`main.c`'s header):

| Macro | What changes |
|---|---|
| `CHATBOX_WEB` | the browser owns the main loop (`emscripten_set_main_loop`); config, faces and emoji come from `/web` in the browser's file system (written by [pi/web/shell.html](../pi/web/shell.html) before `main()`); the keyboard goes through `web_keys.c` |
| `CHATBOX_HTTP_FETCH` | the Matrix dispatcher's transport is `matrix_http_fetch.c` (`emscripten_fetch`) instead of `matrix_http_curl.c`; see `matrix_http.h`. The synchronous calls (`test_api` only) are left out |
| `CHATBOX_NO_MPV_PLAYER` | no `player.c`: music gets no player ops |

## Testing against the mock server

The docker mock answers CORS like Synapse ([development.md](development.md#the-mock-matrix-server)):

```bash
docker-compose up -d mock
cat > pi/build-web/out/chatbox.conf <<'EOF'
homeserver_url = http://localhost:8008
access_token = test_token_123
[contacts]
contact.1.name = TestUser
contact.1.room_id = !testroom:localhost
EOF
make web-serve
curl -X POST 'http://localhost:8008/_test/inject?room=!testroom:localhost' \
  -H 'Content-Type: application/json' -d '{"msgtype":"m.text","body":"Hi!"}'
```

## Notes

- A hidden tab keeps syncing and sending, throttled by the browser to about once a second (the loop runs on a timer, not animation frames).
- The lock screen works as on the kiosk (`sleep_lock_secs`); a key wakes it.
- Logs go to the browser console.
