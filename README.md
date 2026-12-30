# ESP32 Android TV Remote

Firmware that turns a ~$5 ESP32 dev board into a WiFi remote control for a
Chromecast with Google TV (or any Android TV device speaking the **Android TV
Remote protocol v2** — the same protocol the Google TV phone app uses). The
ESP32 keeps a paired, encrypted session with the TV and serves a modern,
phone-friendly web remote to every device on your LAN. No cloud, no app
install, no soldering.

**Features**

- One-time pairing with the TV's on-screen code, done entirely from the web UI
- D-pad, OK, back, home, play/pause; press-and-hold auto-repeat on the d-pad
- Hold-to-confirm power button (a stray tap won't switch the TV off) that
  shows whether the TV is on or off
- Up to 10 app shortcut buttons (deep links), editable in the UI with
  per-button colors, export/import between boards — plus apps on a paired
  **Samsung TV**, picked from a list of what's installed
- Live link status, dimmed controls while reconnecting, and a toast when a
  press doesn't reach the TV
- Keyboard control on desktop (arrows, Enter, Backspace/Esc, H, Space)
- Built-in firmware log viewer and a one-tap **Re-pair with TV**
- Volume/mute — via a **Samsung TV** fallback when paired with one (see
  [Volume control](#volume-control) below); the Android TV Remote protocol
  itself has no volume support on Chromecast with Google TV
- Reachable at `http://tv.local/` via mDNS
- Installable as a **Progressive Web App** — add it to your phone's home
  screen and it opens full-screen, like a native remote app (see
  [Install as an app](#install-as-an-app-pwa) below)
- Auto-reconnects through WiFi blips, TV reboots, and power loss — pairing
  survives everything short of deleting the certificate

## Screenshots

<table>
  <tr>
    <td align="center" width="25%"><img src="docs/screenshots/remote.webp" width="200" alt="Remote: status pill, d-pad, navigation row, volume rocker and app shortcuts"></td>
    <td align="center" width="25%"><img src="docs/screenshots/pairing.webp" width="200" alt="Pairing screen with the 6-character code entered"></td>
    <td align="center" width="25%"><img src="docs/screenshots/shortcuts.webp" width="200" alt="App shortcut editor with label, deep link and color per button"></td>
    <td align="center" width="25%"><img src="docs/screenshots/logs.webp" width="200" alt="Firmware log viewer with the Re-pair with TV button"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>Remote</b></sub></td>
    <td align="center"><sub><b>Pairing</b></sub></td>
    <td align="center"><sub><b>Shortcut editor</b></sub></td>
    <td align="center"><sub><b>Firmware logs</b></sub></td>
  </tr>
</table>

### Using the remote

- **Status pill** (top left): green *Connected*, amber while pairing or
  reconnecting, red when the ESP32 itself can't be reached. While the link is
  down the controls dim, but presses are still queued and sent on reconnect.
- **Power** (top right): **hold** until the ring fills — a quick tap only
  shows a hint. Green = TV on, red = off, amber = unknown / waiting for the
  TV to report back.
- **D-pad**: tap for one step, hold to auto-repeat.
- **Volume rocker**: greyed out unless a volume path exists (see
  [Volume control](#volume-control)).
- **App shortcuts**: tap to launch; **Edit shortcuts** below them to add,
  reorder, recolor, export or import.
- **Terminal icon**: firmware logs, plus **Re-pair with TV**.
- **Keyboard** (desktop): arrow keys, **Enter** = OK, **Backspace**/**Esc** =
  Back, **H** = Home, **Space** = Play/Pause.

---

## Quick start

Hardware: an ESP32 dev board (tested: DOIT ESP32 DevKit v1 / WROOM-32, and
ESP32-C3-MINI-1 4 MB boards) and a Chromecast with Google TV on the same WiFi
network.
Software: [PlatformIO Core](https://platformio.org/install/cli) and `openssl`.

```sh
git clone <this repo> && cd esp32-androidtv

# 1. Generate the client certificate (once — the TV's trust binds to it)
./tools/gen_cert.sh

# 2. Configure WiFi credentials and the TV's IP address
pio run -e <env> -t menuconfig          # menu: "Android TV Remote"

# 3. Build and flash (board plugged in via USB)
pio run -e <env> -t upload

# 4. Pair: open the web UI from any device on the same WiFi
#    http://tv.local/  (or the IP printed on serial)
#    The page switches to "Pair with your TV"; type the 6-character code
#    the TV shows -> Pair -> done.
```

`<env>` is one of the environments in `platformio.ini`:
`esp32doit-devkit-v1` (WROOM-32), `esp32-c3-devkitm-1` (ESP32-C3-MINI-1), or
`telia` (the same C3 board, with its own settings for a Telia box). All build
from the same `main/` sources — pick the one matching your board. `-e` is
required: without it `pio run` stops with an error, so a board can't get
another board's WiFi and TV addresses.

That's it. The remote reconnects automatically on every boot from then on.

> If your board uses a different module, add a new `[env:...]` section in
> `platformio.ini` (any 4 MB-flash ESP32 works; ESP8266 does not — not enough
> RAM for mutual TLS).

---

## Install as an app (PWA)

The web UI ships a PWA manifest and icons, so it installs like a native app
instead of living as a browser tab — worth doing, since it opens full-screen
with no address bar, gets its own home-screen icon, and launches straight
into the remote.

- **iOS (Safari):** open `http://tv.local/`, tap the **Share**
  icon, then **Add to Home Screen**.
- **Android (Chrome):** open the page, tap the **⋮** menu, then **Add to Home
  screen** / **Install app** (Chrome may also prompt automatically).

Once installed, it behaves like any other app on the phone — no browser
chrome, and it reconnects to the ESP32 on launch the same way the page does.

---

## Volume control

**Volume/mute do not work over the Android TV Remote protocol on Chromecast
with Google TV, full stop.** The device reports `volume_max: 0` — it
delegates volume entirely to the TV over HDMI-CEC, a path this protocol has
no access to. This isn't a bug in this firmware; the official reference
Python library (`androidtvremote2`) can't change volume on this hardware
either.

If your TV is a **Samsung** running Tizen (2016+ models — this has been
verified on a 2020 Q60T), the firmware can control volume/mute by talking
directly to the TV's own local WebSocket remote-control API instead,
bypassing the Chromecast entirely:

```sh
pio run -e <env> -t menuconfig    # menu: "Android TV Remote" -> "Samsung TV IP address"
```

- Set it to the Samsung TV's LAN IP (leave empty to disable this entirely —
  the default).
- Flash and boot; the TV shows an on-screen "Allow this device to connect?"
  prompt the first time. Approve it. The firmware saves the pairing token
  (NVS) so future boots don't prompt again.
- Once connected, the web UI's volume buttons un-grey and work — see the
  connection status via the log viewer (terminal icon, top bar) if it's not
  showing up.

This is a hard requirement of the TV brand: there's no generic way to
control volume for non-Samsung TVs without adding hardware (IR blaster or an
HDMI-CEC breakout), which this project doesn't do. If your TV isn't Samsung,
volume buttons stay disabled.

---

## How it works

Three connections, two protocols:

| Leg | Transport | Purpose |
|-----|-----------|---------|
| ESP32 → TV `:6467` | mutual TLS, protobuf | one-time pairing (trust setup) |
| ESP32 → TV `:6466` | mutual TLS, protobuf | control: keys, app links, keepalive |
| browser → ESP32 `:80` | plain HTTP | the web remote UI + JSON API |

The TV-facing legs re-implement
[`tronikos/androidtvremote2`](https://github.com/tronikos/androidtvremote2)
in C: length-delimited protobuf frames (nanopb) over mbedTLS, presenting a
self-signed RSA-2048 client certificate. During pairing the TV shows a code;
the firmware proves knowledge of it by hashing both certificates' RSA key
material with the code's nonce (SHA-256). After the TV acknowledges, it
trusts that certificate forever — future sessions skip pairing.

The browser leg is deliberately plain HTTP with no auth: same trust model as
any home IoT admin page. Don't port-forward it to the internet.

Only one FreeRTOS task (`tv_session`) ever touches the TLS socket. HTTP
handlers drop commands into queues; the session task drains them, paced at
50 ms per key (the TV closes the session if keys arrive faster than a human
remote could send them).

## HTTP API

| Endpoint | Method | Body / Response |
|----------|--------|-----------------|
| `/` | GET | the remote UI |
| `/api/status` | GET | `{"paired":bool,"connected":bool,"state":str,"power":str,"volume":{level,max,muted},"samsung":{connected:bool},"version":str}` — `power` is `on` / `off` / `unknown` |
| `/api/pair` | POST | `{"code":"A1B2C3"}` → `{"ok":bool}` (only valid in `wait_code` state) |
| `/api/key` | POST | `{"key":"DPAD_UP","direction":"SHORT"}` — one of `DPAD_UP`/`DPAD_DOWN`/`DPAD_LEFT`/`DPAD_RIGHT`/`DPAD_CENTER`, `BACK`, `HOME`, `POWER`, `VOLUME_UP`/`VOLUME_DOWN`/`VOLUME_MUTE`, `MEDIA_PLAY_PAUSE`, `SEARCH`, `KEYCODE_` prefix optional (others return 400); direction `SHORT` (default) / `START_LONG` / `END_LONG`. `VOLUME_UP`/`VOLUME_DOWN`/`VOLUME_MUTE` reroute to the Samsung TV fallback when the Chromecast can't handle them (see [Volume control](#volume-control)) |
| `/api/app` | POST | `{"link":"netflix://home"}` — app deep link; `samsung:<app id>` launches an app on the Samsung TV instead |
| `/api/samsung/apps` | GET | `{"apps":[{"name":"YouTube","id":"111299001912"},...]}` — well-known apps installed on the Samsung TV (takes a few seconds); 504 while the TV's "Allow" prompt is pending, 500 if the TV is unreachable |
| `/api/shortcuts` | GET | `{"items":[{"label":"Netflix","app_id":"netflix://home","color":"#e50914"},...]}` — the app shortcut buttons (defaults: Netflix, YouTube); `color` is left out when not set |
| `/api/shortcuts` | POST | same shape → `{"ok":true}`; max 10 items, label ≤ 31 chars, `app_id` ≤ 127 chars, `color` optional (`#rrggbb`); saved to NVS |
| `/api/logs` | GET | `?after=<n>` → `{"next":n,"dropped":bool,"text":str}` — new firmware log lines from the in-RAM ring buffer |
| `/api/repair` | POST | `{}` with `Content-Type: application/json` → `{"ok":true}`, then reboots into pairing (TV shows a new code). Keeps shortcuts and the Samsung token. Also in the UI: logs panel → **Re-pair with TV** |

`state` values: `boot`, `pairing`, `wait_code`, `pair_failed`, `paired`
(control channel down/reconnecting), `connected`.

## Repo layout

```
main/               firmware sources (one .c/.h per subsystem)
  net_tls.*         mutual-TLS client (mbedTLS)
  proto_frame.*     varint length-delimited framing (transport-agnostic)
  pairing.*         pairing state machine + secret computation
  remote.*          control channel: configure, keepalive, keys, app links
  samsung_tv.*      Samsung TV volume fallback + app launch/picker (optional)
  shortcuts.*       app shortcut list: defaults, validation, NVS blob
  webserver.*       esp_http_server routes + mDNS
  app_state.*       shared status struct + command queues
  store.*           NVS persistence (paired flag, Samsung token, shortcuts)
  logbuf.*          in-RAM ring buffer feeding the web log viewer
  version.h         FW_VERSION (auto-bumped by semantic-release)
  proto_gen/        GENERATED nanopb code — never edit by hand
components/nanopb/  vendored nanopb 0.4.9.1 runtime
proto/              .proto files (verbatim from the reference) + nanopb .options
web/index.html      the whole web UI (inline CSS/JS), embedded into firmware
certs/              client cert/key (gitignored — generate with tools/gen_cert.sh)
test/               host unit tests + golden-byte generators
tools/              gen_cert.sh, gen_proto.sh, test_host.sh, bump_version.sh
```

## Development

```sh
pio run -e <env>              # build one env (repeat -e for more)
pio run -e <env> -t upload    # flash
pio run -e <env> -t monitor   # serial log, 115200 baud
./tools/test_host.sh          # host-side unit tests (framing vs. golden bytes)
./tools/test_web.sh           # web UI layout tests (headless Chromium)
```

- **Protos changed?** `pip install nanopb==0.4.9.1`, then `./tools/gen_proto.sh`
  (generator version must match `components/nanopb/`).
- **Golden test vectors**: `test/gen_golden.py` (framing) and
  `test/gen_pairing_oracle.py` (pairing secret) generate the `.inc` files from
  the reference implementation. The pairing oracle is derived from *your*
  client cert — rerun it if the cert is ever regenerated.
- **Web UI changes** live in `web/index.html` and are embedded at build time —
  edit, `pio run -e <env> -t upload`, refresh the page (it's served `no-store`, so no
  cache tricks needed). Run `./tools/test_web.sh` first (one-time setup:
  `cd test/web && npm ci && npx playwright install chromium`): it loads the
  page against a mock API on emulated phones, including iPhone home-screen
  installs with their real status-bar insets, and fails if the header slides
  under the status bar or the remote stops fitting on one screen.
- `CLAUDE.md` records protocol ground truth and hard-won device quirks — read
  it before touching pairing, keepalive, or key-direction logic.

## Releases

PR titles (and thus squash-merge commit messages on `main`) must follow
[Conventional Commits](https://www.conventionalcommits.org/) — e.g. `feat:
add IR blaster support`, `fix: reconnect backoff overflow`. A GitHub Action
([`pr-title.yml`](.github/workflows/pr-title.yml)) blocks merging otherwise.

On every push to `main`, [`release.yml`](.github/workflows/release.yml) runs
[semantic-release](https://semantic-release.gitbook.io/): it reads commits
since the last tag, decides whether a release is warranted (`fix:` → patch,
`feat:` → minor, `BREAKING CHANGE:` in the body → major), bumps
`main/version.h` and `CHANGELOG.md`, and publishes a tag + GitHub Release.
Nothing to run by hand — just write conventional commit messages.

## App shortcut buttons

The colored buttons under the remote are app **deep links** sent through
`RemoteAppLinkLaunchRequest`. They're configured from the web UI — no
reflashing:

1. Tap **Edit shortcuts** under the buttons.
2. **+ Add shortcut**, give it a label and a deep link. Use ↑ / ↓ to reorder,
   ✕ to remove, and the swatch to pick a button color (well-known apps get
   their brand color automatically).
3. **Save** — the list is stored on the ESP32 (NVS), so every phone sees the
   same buttons and colors. (Before colors were stored on the board, each
   browser kept its own; open the editor and Save once to move yours over.)

Limits: 10 shortcuts, labels up to 31 characters, links up to 127.

**Finding a link that works.** Test candidates live against your TV first:

```sh
curl -X POST http://tv.local/api/app \
     -H 'Content-Type: application/json' \
     -d '{"link":"https://www.disneyplus.com"}'
```

Known-working examples (may vary by app version):

| App | Link |
|-----|------|
| YouTube | `https://www.youtube.com/tv` |
| Netflix | `netflix://home` |
| Disney+ | `https://www.disneyplus.com` |
| Prime Video | `https://app.primevideo.com` |
| Spotify | `spotify://` |
| YouTube Music | `https://music.youtube.com` |
| TV4 Play | `tv4play://` |

Many apps accept their website URL as a deep link. If nothing happens on the
TV, search "<app name> android tv deep link" — anything the app registers as
an Android intent filter works.

`market://launch?id=<package>` opens an app by its package name on some TVs,
but not all: a Telia box (Telia Nordic STB, DV8919) drops the control
connection every time it gets one, and the remote has to reconnect.

### Apps on a Samsung TV

With the [Samsung TV fallback](#volume-control) paired, a shortcut can also
launch an app on the Samsung TV itself (this switches the TV away from the
Chromecast's input). In the editor, tap **Add apps from Samsung TV**: the
ESP32 checks a built-in list of popular apps (Netflix, YouTube, Prime Video,
Disney+, Apple TV, Max, Spotify, Deezer, Plex, Twitch, Jellyfin) against the
TV and lists the installed ones; **Add** creates a shortcut with the link
`samsung:<app id>`. Any other app can be added by typing its Samsung app ID
the same way (e.g. `samsung:3201606009684` = Spotify).

Why a fixed list: Tizen 5 TVs (2020 on) no longer answer the WebSocket
"list installed apps" command, so each known ID is probed with the TV's REST
API (`GET http://<tv>:8001/api/v2/applications/<id>`, 200 = installed).

The first time, the TV shows an **Allow** prompt for the ESP32 and holds the
request until you answer, so the picker says to choose Allow on the TV and
then tap **Try again**. After that the TV remembers the device (Settings →
General → External Device Manager → Device Connection Manager → Device
List), so give the ESP32 a fixed IP in your router to avoid being asked
again.

### Moving shortcuts to another board

In the web UI, open **Edit shortcuts** → **Export to file** on the old board,
then **Import from file** on the new one, check the list, and press **Save**.
Nothing is written to the board until Save. The file is the same JSON as
`GET /api/shortcuts`, so on firmware older than
this feature (no Export button) just open
`http://tv.local/api/shortcuts` (`http://androidtv-remote.local/...` before
0.9.0) and save the page as a `.json`
file instead. Firmware that old doesn't store colors, so those files import
with the default brand colors.

## Device quirks (learned the hard way)

- **Only one board per TV.** Pairing a second board (verified with a WROOM
  and a C3 on one Chromecast with Google TV, 2026-12-14) makes the TV drop
  the first one: its control channel then fails every TLS handshake with
  `-0x0050` (connection reset), and because it still thinks it's paired it
  never asks for a new code. Re-pairing the first board knocks out the
  second in turn. Both boards had their own keypair; giving them different
  `client_name`s in the pairing request did **not** help. Untested
  suspects: both certs share `CN=esp32-androidtv`, and both send
  `package_name = "atvremote"`. Use one board per TV; to switch boards, use
  **Re-pair with TV** (logs panel) on the one you keep.
- **Volume/mute can't work over the Android TV Remote protocol, period.**
  The Chromecast reports `volume_max: 0` and delegates volume to the TV over
  HDMI-CEC; the reference Python library can't change it either. See
  [Volume control](#volume-control) for the Samsung TV fallback — the UI
  greys the volume buttons unless that's connected. A Telia box (Telia Nordic
  STB, DV8919) also reports `max: 0`, so it uses the same fallback.
- **Samsung's WebSocket remote API needs `wss://:8002`, not `ws://:8001`.**
  The simpler-looking plain-HTTP port (which some references suggest is
  enough) got an instant `ms.channel.unauthorized` with no on-screen prompt
  on a 2020 Tizen TV — only the TLS port actually triggers pairing. Needs
  `CONFIG_ESP_TLS_INSECURE`/`CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY` since
  esp-tls refuses an unverified connection otherwise (self-signed TV cert).
- **The TV closes the session on rapid long-press pairs.** Taps must be sent
  as `SHORT`; the `START_LONG`/`END_LONG` pair is reserved for real holds
  (the UI uses a 300 ms threshold).
- **Keys must be paced.** Queued keys go out 50 ms apart; back-to-back writes
  make the TV drop the connection.
- **The TV doesn't ping reliably.** After 10 s of silence the firmware sends
  its own ping probe and reconnects only if it goes unanswered — a fixed
  idle-disconnect kills healthy sessions.

## Troubleshooting

- **Upload fails with "No serial data received"** — the CH340 on DOIT boards
  can't handle high baud; `upload_speed = 115200` is already set, but check
  your cable (must be data-capable).
- **Device bootloops after adding an HTTP route** — `max_uri_handlers` (14,
  13 in use) is full; raise it in `webserver.c`.
- **Web page unreachable but serial says connected** — check that your
  browser device and the ESP32 are on the *same* SSID; guest networks often
  isolate clients from other networks (this cost us an evening).
- **Two boards on the same network** — both announce
  `tv.local`. Whichever boots first keeps that name; the other
  renames itself to `http://tv-2.local/`. With the other board
  off, or booted after, a board always gets the plain name. If both power up
  together (e.g. after a power cut), either one may win. Phones can cache the
  old answer for a minute after you switch boards; toggle WiFi to refresh.
- **Remote says paired but never connects; log shows `handshake failed:
  -0x0050`** — the TV no longer trusts this board's cert, usually because
  another board paired with the same TV since (see
  [Device quirks](#device-quirks-learned-the-hard-way)). Open the logs panel
  → **Re-pair with TV**, then enter the new code.
- **TV shows no pairing code** — make sure the Chromecast is awake, and that
  `ATV_TV_IP` (menuconfig) matches its current IP; a DHCP change moves it.
- **Re-pairing needed** (TV factory reset, status stuck reconnecting, etc.):
  open the logs (terminal icon) → **Re-pair with TV**. The ESP32 forgets the
  pairing, restarts, and the pairing screen appears once the TV shows a new
  code; shortcuts and the Samsung token are kept. If the TV still lists an
  old entry, remove it under Settings → Remotes & Accessories. Last resort:
  `pio run -e <env> -t erase` + reflash (wipes all NVS). Keep `certs/` —
  regenerate only if you also intend to re-pair.
- **First build on Arch/Python 3.14** — the espressif32 builder pins
  `pydantic<2.12`, which can't build on 3.14. Install
  `idf-component-manager`, `esp-idf-kconfig`, and `pydantic>=2.12` into
  `~/.platformio/penv/.espidf-*/` manually and create
  `~/.platformio/packages/framework-espidf@3.50503.0/.pio_skip_pypackages`
  (the IDF 5.5.3 package `platformio.ini` pins; details in
  `PLAN.md` §0).

## Security model

The client key in `certs/` is the device's identity — anyone holding it (and
LAN access) can control your TV. It's gitignored; keep it that way. The web
UI is unauthenticated by design and must stay LAN-only.
