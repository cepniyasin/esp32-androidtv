# ESP32 Android TV Remote

ESP-IDF firmware (built with PlatformIO) that pairs with and controls a Chromecast with Google TV over the Android TV Remote protocol v2, exposing a browser-based remote UI on port 80. Full spec: `PLAN.md` — read it before large changes; it defines the phases, risks, and acceptance tests.

## Build / flash / monitor

```
pio run -e <env>                    # build one target, e.g. esp32-c3-devkitm-1 (repeat -e for more)
pio run -e <env> -t upload          # flash
pio run -e <env> -t monitor         # serial log (115200)
pio run -e <env> -t menuconfig      # set WiFi SSID/password (menu "Android TV Remote")
```

`-e` is required: without it `pio run` stops with an error on purpose (stub env in `platformio.ini`), because `-t upload` would flash every env in turn and leave a C3 with the wrong WiFi/TV settings. A new env must also be added to the build list in `.github/workflows/build.yml`.

WiFi credentials live in Kconfig (`ATV_WIFI_SSID` / `ATV_WIFI_PASSWORD`, set via menuconfig → stored per-env in `sdkconfig.<env>`, gitignored local state — each board target keeps its own WiFi config).

Target boards (three `platformio.ini` envs, same `main/` sources — no core-pinning or board-specific code paths, so all build from one codebase):
- `esp32doit-devkit-v1` — DOIT ESP32 DevKit v1, WROOM-32 (dual-core Xtensa), 4 MB flash, no PSRAM.
- `esp32-c3-devkitm-1` — ESP32-C3-MINI-1 (single-core RISC-V), 4 MB flash, no PSRAM.
- `telia` — same C3 board and firmware, separate `sdkconfig.telia` for a Telia box (Telia Nordic STB, DV8919). Verified with the reference library: pairs, d-pad works, `volume_info` max is 0, so volume uses the Samsung fallback.

## Layout

- `main/` — app sources (one `.c/.h` pair per subsystem, per PLAN.md §layout)
- `main/proto_gen/` — **generated** nanopb code; never edit by hand. Regenerate with `tools/gen_proto.sh` (needs `pip install nanopb==0.4.9.1`; generator version must match the runtime in `components/nanopb/`).
- `components/nanopb/` — vendored nanopb 0.4.9.1 runtime (pb_common/pb_encode/pb_decode).
- `proto/` — `.proto` + `.options` files copied verbatim from `tronikos/androidtvremote2`. Do not edit the `.proto` files; tune sizes only in `.options`.
- `web/index.html` — the single-page remote UI, embedded into the binary.

## Protocol ground truth

Reference checkout: clone `https://github.com/tronikos/androidtvremote2`; the files that matter are `src/androidtvremote2/{pairing,remote,base}.py` and the two `.proto` files. **The Python source wins over any prose, including this file.**

Facts already verified against `pairing.py` / `remote.py` (v2 protocol):

- **Framing** (both ports): varint message length, then the protobuf bytes. Handle partial TCP reads.
- **Pairing (port 6467, `OuterMessage`, always `protocol_version=2`, `status=STATUS_OK=200`):**
  1. send `pairing_request` (service_name=`"atvremote"`, client_name arbitrary) → recv `pairing_request_ack`
  2. send `options` (preferred_role=ROLE_TYPE_INPUT, one input_encoding {HEXADECIMAL, symbol_length 6}) → recv `options`
  3. send `configuration` (client_role=INPUT, same encoding) → recv `configuration_ack` → TV now shows the code
  4. user submits 6-hex-digit code → compute secret → send `secret` → recv `secret_ack` = paired
- **Pairing secret** (`pairing.py:async_finish_pairing`): `SHA256(client_N ++ client_E ++ server_N ++ server_E ++ nonce)` where each modulus/exponent is the byte sequence of Python `bytes.fromhex(f"{n:X}")` — i.e. **minimal big-endian, no leading zero, but the exponent is formatted as `f"0{e:X}"`** (65537 → `010001`, 3 bytes). Nonce = hex-decode of code chars [2:6] (2 bytes). Verify `hash[0] == int(code[0:2],16)` before sending. Server cert comes from the live TLS session (DER), client cert is our own.
- **Control (port 6466, `RemoteMessage`):** TV sends `remote_configure` first → reply with our `remote_configure` (`code1` = active feature bits, device_info{unknown1=1, unknown2="1", package_name="atvremote", app_version="1.0.0"}). TV sends `remote_set_active` → reply `remote_set_active{active=features}`. `remote_start.started` signals ready. Answer every `remote_ping_request` with `remote_ping_response{val1=req.val1}` (TV pings ~5 s; 3 misses = disconnect; reference disconnects itself after 16 s idle).
- **Keys:** `remote_key_inject{key_code, direction}`; keycode names/numbers are the `RemoteKeyCode` enum in `remotemessage.proto`. `SHORT` for taps; `START_LONG`/`END_LONG` press-release pair for press-and-hold auto-repeat. `POST /api/key` takes an optional `direction`; the web UI uses pointerdown/up for d-pad holds.
- **Volume does NOT work on this Chromecast HD via this protocol — confirmed with the reference Python library itself** (its `volume_info` reports `max: 0`): the device delegates volume to the TV over HDMI-CEC and its physical remote uses IR, a path this protocol doesn't have. No key/direction combination changes volume; do not chase this as a firmware bug again. `remote_set_volume_level.volume_max == 0` is the runtime signal; the web UI greys volume buttons when it sees it. Also: **rapid `START_LONG`/`END_LONG` pairs make the Chromecast close the control connection** (first seen with mute, then with fast d-pad tapping). Taps must send a single `SHORT`; send the long pair only for a genuine hold (web UI uses a 300 ms threshold before `START_LONG`).
- **Keepalive reality:** the Chromecast HD does NOT ping every 5 s as the reference assumes — it can stay silent >16 s. Never use a fixed idle disconnect; probe with our own `remote_ping_request` after ~10 s of silence and reconnect only if the reply doesn't arrive (implemented in `remote.c`).
- Both TLS connections: present our self-signed RSA-2048 client cert (`certs/`), skip server verification. Same cert for pairing and control — regenerating it breaks the TV's trust.

### Samsung TV fallback (volume)

Since volume can't be controlled via the Android TV Remote protocol on this hardware, `main/samsung_tv.c` talks directly to a Samsung Tizen TV's own local remote-control API as a fallback — verified against `xchwarze/samsung-tv-ws-api` (the library behind Home Assistant's `samsungtv` integration):

- **Endpoint:** `wss://<CONFIG_ATV_SAMSUNG_TV_IP>:8002/api/v2/channels/samsung.remote.control?name=<base64 app name>`, TLS with server-cert verification skipped (`skip_cert_common_name_check=true`, no CA configured — same trust posture as the Chromecast's cert in `net_tls.c`). `name` is base64 of a display string shown on the TV's pairing prompt; this firmware hardcodes `RVNQMzIgUmVtb3Rl` = `base64("ESP32 Remote")`. **Confirmed on hardware (2020 Q60T, Tizen):** the plain `ws://:8001` variant that some references describe as simpler does *not* work here — the TV replies instantly with `{"event":"ms.channel.unauthorized"}` and closes the socket without ever showing the on-screen prompt. Only `wss://:8002` actually triggers the prompt on this firmware.
- **First connection:** the TV shows an on-screen "Allow this device?" prompt. On approval it sends `{"event":"ms.channel.connect","data":{"token":"..."}}`; save the token (NVS, `store_get/set_samsung_token`) and append `&token=<token>` to the URL on future connections to skip the prompt.
- **Key press:** `{"method":"ms.remote.control","params":{"Cmd":"Click","DataOfCmd":"KEY_VOLUP","Option":"false","TypeOfRemote":"SendRemoteKey"}}` (`DataOfCmd` is `KEY_VOLUP`/`KEY_VOLDOWN`/`KEY_MUTE`). Click-only — no `START_LONG`/`END_LONG` equivalent, so a held volume button steps once per press rather than auto-repeating.
- Routing lives in `webserver.c:key_post_handler`: a `VOLUME_UP`/`VOLUME_DOWN`/`VOLUME_MUTE` key is sent to the Samsung TV instead of the Chromecast only when `g_atv_status.vol_max == 0` **and** `g_samsung_status.connected` — everything else is unaffected.
- Unlike `net_tls.c`, `esp_websocket_client_send_text()` is safe to call from any task (library-internal locking), so the HTTP handler calls it directly — no dedicated writer task/queue for this path.
- Empty `CONFIG_ATV_SAMSUNG_TV_IP` (Kconfig) disables the feature entirely; `samsung_tv_init()` no-ops.
- **App launch:** `{"method":"ms.channel.emit","params":{"event":"ed.apps.launch","to":"host","data":{"action_type":"DEEP_LINK","appId":"<id>","metaTag":""}}}` (samsungtvws `launch_app` default). Shortcut links `samsung:<appId>` route there from `app_post_handler`; IDs are restricted to `[A-Za-z0-9._-]` before being put into JSON.
- **No installed-app list on Tizen 5+:** `ed.installedApp.get` gets no reply on 2020+ TVs (samsung-tv-ws-api issue #23, maintainer: "Tizen 5 dont suport this command anymore"; the Q60T is Tizen 5.5). `GET /api/samsung/apps` therefore probes a hardcoded `KNOWN_APPS` list in `samsung_tv.c` with REST `GET http://<ip>:8001/api/v2/applications/<id>` (200 = installed). Plain HTTP, not `:8002` TLS, on purpose: it runs in the httpd task (8 KB stack), too tight for an mbedTLS handshake. **Confirmed on the Q60T:** REST on :8001 returns `200 {"id","name","running","version","visible"}` for an installed app, but only from an allowed device. A new device gets an on-screen "Allow" prompt and the request hangs until it's answered, so the probe returns 504 when the connection succeeds but no reply comes (the UI says to choose Allow on the TV, then retry). The TV remembers allowed devices in its Device Connection Manager list, apparently by network identity (no token on REST).

## Constraints & conventions

- Only the TV-session FreeRTOS task writes to the TLS socket. HTTP handlers post commands to its queue (PLAN.md §4.5).
- No TLS/auth on the port-80 web UI — trusted-LAN only, by design.
- **Web UI top spacing is load-bearing:** as an iPhone home-screen app, iOS dims a band ~32pt below the status-bar inset; the header — and the full-screen log/shortcut-editor panels, which share the `--top-pad` CSS variable — must start ≥ inset + 36px, and must not be `sticky`/`fixed` at `top:0`. Confirmed on a real iPhone (header looked cut off after the top padding was reduced). `./tools/test_web.sh` (CI job `web-ui`) guards this and the one-screen fit — run it after any layout change.
- `RemoteVoicePayload.samples` and `RemoteError.message` are nanopb callbacks (unused; voice is out of scope on ESP32).
- Before implementing the pairing secret in C, build the Python hash oracle (PLAN.md §5) and unit-test against it.
- **Commit/PR messages must be Conventional Commits** (`feat:`, `fix:`, `chore:`, etc.) — CI enforces the PR title, and `main/version.h`/`CHANGELOG.md`/GitHub Releases are now generated from it by semantic-release (`.releaserc.json`, `.github/workflows/release.yml`). Don't hand-edit `FW_VERSION` or `CHANGELOG.md` — they're overwritten by the release workflow on the next push to `main`.
- **All changes go through a PR — no direct pushes to `main`** (decided 2026-07-20). Branch, commit, `gh pr create`, merge (squash) via the PR, even for small/solo changes. The PR title is what semantic-release reads, so it still has to follow Conventional Commits.
- **Do not add `Co-Authored-By: Claude ...` (or any Claude/model attribution) to commit messages.** The repo's history was deliberately rewritten once to strip this out — don't reintroduce it.

## Phase status

- [x] Phase 0 — scaffolding (PlatformIO + espidf, nanopb vendored, codegen, WiFi bring-up)
- [x] Phase 1 — mutual TLS to :6467 (verified against the real Chromecast HD)
- [x] Phase 2 — protobuf framing (host tests: `tools/test_host.sh`, golden bytes from reference lib in `test/`)
- [x] Phase 3 — web server bring-up (+mDNS, verified from LAN; hostname is now `tv.local`, was `androidtv-remote.local`)
- [x] Phase 4 — pairing state machine + secret (live-paired with the Chromecast HD via the web form). NOTE: if `tools/gen_cert.sh` ever regenerates the cert, rerun `test/gen_pairing_oracle.py` — `test/golden_pairing.inc` is derived from the local client cert.
- [x] Phase 5 — control channel + keepalive (verified: stays connected, auto-reconnects)
- [x] Phase 6 — key injection (verified: web buttons drive the TV)
- [x] Phase 7 — web UI polish (SVG icon remote layout, Netflix/YouTube via `POST /api/app`; verified on phone)
- [x] Phase 8 — robustness (reconnect w/ backoff ≤15 s, ping-probe keepalive, WiFi PS off for latency, command requeue across reconnects, LWIP sockets 16, LRU purge, immediate WiFi retry)
