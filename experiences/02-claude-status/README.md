# 02 — Claude status

A live status display for Claude Code, running on the same round AMOLED
panel as `01-breathing-ring`. The board joins your WiFi, runs a small HTTP
server, and Claude Code hooks on your host machine POST it a status
update on every session event — a colored, animated ring plus text tells
you at a glance whether Claude is thinking, running a tool, blocked
waiting on your approval, or done, for however many sessions you have
running at once.

Unlike 01, message passing here is entirely over **WiFi**, not the serial
link — the USB-C cable only powers the board.

## Setup from scratch (new machine, same board)

Everything below assumes the board itself is already the confirmed
`ESP32-S3-Touch-AMOLED-1.43` V2 revision this repo targets (see the root
`README.md` and `docs/hardware.md` if you're not sure) — if you're setting
up a second machine to talk to a board someone else already flashed, skip
to step 4.

**0. Toolchain.** First time using ESP-IDF on this machine? Follow
`docs/esp-idf-setup.md`. Flashing from WSL specifically (USB passthrough
via usbipd-win) needs `docs/wsl-usb-passthrough.md` too.

**1. WiFi credentials.**

```bash
cd experiences/02-claude-status
cp main/wifi_secrets.h.example main/wifi_secrets.h
```

Edit `wifi_secrets.h` and fill in your **2.4GHz** SSID/password (the
ESP32-S3 has no 5GHz radio). Optionally also fill in the commented-out
`WIFI_STATIC_IP`/`WIFI_STATIC_GATEWAY`/`WIFI_STATIC_NETMASK` block right
below it to pin the board to a fixed address instead of taking a DHCP
lease that can change later — see `docs/networking.md`'s "Static IP"
section for how to pick one safely. This file is gitignored; it never gets
committed.

**2. Flash it.**

```bash
get_idf   # or: source ~/esp/esp-idf/export.sh
idf.py set-target esp32s3
idf.py -p /dev/ttyACM0 build flash monitor   # adjust the port for your OS
```

Watch the panel: a dim slate ring while WiFi associates, then a green
`READY` card showing the board's IP address for ten seconds before it
settles into a dim idle screen. Note that IP (or, if you set a static one
in step 1, you already know it).

**3. Point the host script at the board, and test it.**

```bash
python3 host/orrery_claude_hook.py --set-board <the-ip-you-saw>
python3 host/orrery_claude_hook.py --test   # walks every state on the panel, no Claude Code needed
```

`--set-board` probes the address, confirms it's actually this board (not
some other device answering on port 80), and saves it to
`~/.orrery/board`. If you didn't set a static IP, that address can change
later (router reboot, lease expiry) — re-run `--set-board` if the board
stops updating, or use `--scan` if you've lost track of the IP (see
`docs/claude-hooks.md`'s troubleshooting section).

**4. Wire it into Claude Code.** Merge `host/settings.snippet.json` into
`~/.claude/settings.json`, replacing every `$H` in it with the **absolute**
path to `host/orrery_claude_hook.py` on this machine (it must be absolute —
`${CLAUDE_PROJECT_DIR}` won't work here, since this hook is meant to apply
to every project, not just this repo). If you already have other hooks
configured, merge the `"hooks"` object rather than replacing it — hooks
are additive across events. Full details, including what each of the
eight wired events does and why, are in `docs/claude-hooks.md`.

That's it — start (or resume) any Claude Code session on this machine and
the ring should react.

## What it looks like

A ring around the edge of the panel, glow-layered the same way as 01's
flame ring, plus a small Claude-orange mascot standing in the middle of
it, both colored and animated by the highest-priority thing any of your
active Claude Code sessions is doing right now:

| State | Ring | Motion | Mascot |
|---|---|---|---|
| needs your approval | amber | panel brightness breathes | one hand raised, eyes sweeping |
| waiting on you (idle prompt) | violet | slow spin | looks around, blinks |
| a tool is running | cyan | fast spin | holds and turns a cyan prop |
| Claude is thinking | blue | medium spin | walks in place |
| a session looks dead (no update in 2 minutes) | dull ochre | still | slumped, faded colors |
| Claude hit an abnormal stop | red | still | droops |
| just finished | green, briefly | still | stomps and throws confetti, twice, then settles into a grin |
| idle | near-black | still | sleeps, breathing gently |

A single 28px word under the mascot names the state (`WORKING`,
`RUNNING`, `APPROVE?`, `WAITING`, `DONE`, `ERROR`, `IDLE`, `STALLED`) in
the same color as the ring — color, ring motion, and mascot animation are
three redundant channels for the same fact, so the display stays legible
even to a red/green colorblind viewer glancing at only one of them. The
project name, tool name, detail string, elapsed timer, and multi-session
summary that used to fill the rest of the panel are gone from the
display, but not from the firmware: they still round-trip through
`POST /event` and are still visible on `GET /sessions` (see the HTTP API
section below) — a glance answers "does this need me," and `curl` answers
"what exactly is it doing."

A row of small dots above the ring shows every other active session at a
glance, each colored by its own state, with the one currently on screen
(the "focus" session) drawn larger. The WiFi-connecting, post-connect
`READY`, and no-session idle screens get a mascot too (looking around,
waving, and sleeping respectively) — see "The other screens" below.

## Why the mascot is nothing but rectangles

The mascot is a deliberate copy of the idiom in Anthropic's own site
animations (reverse-engineered in
["Reverse-Engineering Claude AI's Mascot Animations with SVG and GSAP"](https://tympanus.net/codrops/2026/05/05/reverse-engineering-claude-ais-mascot-animations-with-svg-and-gsap/)):
the character is built **entirely from rectangles — no paths, no
curves** — and animated purely by translating, resizing, and swapping
between discrete frames. That maps directly onto LVGL: `mascot.c` builds
the rig from ten plain `lv_obj`s (`lv_obj_create` + a finite
`lv_obj_set_style_radius`, the same construction `app_circle` uses with
`LV_RADIUS_CIRCLE`), each with a rest position/size relative to a shared
origin, and every animation is a table of per-part `(dx, dy, dw, dh)`
offsets from that rest pose.

**Nothing here ever rotates.** `lv_obj_set_style_transform_rotation`
forces LVGL's software renderer into `LV_LAYER_TYPE_TRANSFORM`, which
allocates a temporary layer buffer *inside the draw pass* — on a board
with roughly 130KB of internal RAM left after WiFi (see
`docs/networking.md`), a per-frame draw-time allocation is exactly the
failure mode that budget exists to avoid. `LV_USE_MATRIX` and
`LV_USE_VECTOR_GRAPHIC` are both off in this experience's `sdkconfig`
regardless. Every lean or tilt in the animation tables is done by
offsetting the head and torso against fixed legs instead — the same trick
the original SVG mascot uses.

## One phase clock, not twenty tweens

Each mascot animation is driven by a single `lv_anim_t` sweeping a phase
value from 0 to 1000, whose exec callback derives a discrete frame index
and repositions every part from that frame's row in a `const` offset
table (flash, not RAM). This mirrors the pattern `status_ui.c` already
uses for the ring's spin and breathe animations: the animated object
itself (or a stable placeholder, for the mascot's case a zero-size
"anchor" object) is passed as the animation's `var`, so
`lv_anim_delete(var, exec_cb)` can find and cancel *exactly* one running
animation before the next one starts.

The alternative — one tween per limb — was rejected because canceling ~8
independent tweens on every state change is 8 chances to miss one and
leave a limb twitching under the next pose, and because relations like
"the head bob runs at the torso's frequency" have to be re-derived by eye
instead of being structural. A single phase clock also composes cleanly
with the existing "only restart on a real state change" guard
(`apply_state_key()`'s `s_last_ring_key` comparison in `status_ui.c`):
`mascot_set_anim()` is itself idempotent, so a state that holds for ten
minutes starts its walk cycle exactly once, not five times a second.

Frames are discrete steps, not interpolated tweens between them — snappier
at arm's length, integer-only, and consistent with the "translate, resize,
swap frames" vocabulary above.

## Burn-in on the idle screen

The no-session idle screen (mascot asleep, `IDLE` + the board's IP) can
sit on the panel for hours or days unattended, which on AMOLED is the one
real risk in this whole design. Two mitigations, both in `mascot_tick()`:
the sleeping/slumped mascot and its accompanying labels drift a few
pixels left and right on an 8-minute cycle, and the mascot renders in a
dimmer, desaturated palette (`MP_DIM`) — the same reasoning that already
kept the idle screen's IP text deliberately dim before the mascot existed.

## The other screens

Every screen shares the same mascot ground line and the same 28px "word"
line beneath it, so there's one layout instead of several special cases:

| Screen | Mascot | Big word (28px) | Small line (14px) |
|---|---|---|---|
| WiFi connecting | looks around | `CONNECTING` | — |
| WiFi lost, retrying | slumped, faded | `WIFI LOST` | `retry N - <reason>` |
| `READY` card (10s after connect) | waves | **the board's IP** | `READY` |
| idle, no session | sleeps, dim, drifting | `IDLE` | the IP, dim, drifting |

On the `READY` card the IP is deliberately the biggest, least ambiguous
thing on the panel — it's the number you have to type into
`orrery_claude_hook.py --set-board` — with `READY` demoted to the small
line below it rather than above; the mascot waves off to the side without
crowding it.

## Why the board runs the HTTP server, not the host

The natural-seeming alternative is a host-side service the board polls,
or vice versa with the host pushing over a socket it opens. Both add a
second long-running process and a network hop for no benefit here — but
there's also a hard constraint that settles it either way if you develop
from WSL2: **WSL2's NAT lets outbound connections through but blocks
inbound ones to the host.** A host-side server would simply be
unreachable from the board. Flipping it — board listens, host POSTs out —
sidesteps that entirely, and happens to be simpler everywhere else too.
See `docs/networking.md` for the rest of the WiFi bring-up story
(credentials, mDNS, the internal-RAM budget).

## Why a queue, not `app_lock()` in the HTTP handler

LVGL isn't thread-safe, and the HTTP handler runs on its own FreeRTOS task
(`esp_http_server`'s task), not the LVGL task. The tempting quick fix is
having the handler call `app_lock()`/`app_unlock()` directly while it
updates the session table and redraws. That's the wrong call here for two
reasons:

1. **It couples response latency to render latency.** Taking the LVGL
   mutex means the HTTP response can't return until whatever the LVGL
   task is doing finishes — which, if you happen to hit `app_screenshot()`
   mid-request, is *seconds*, not milliseconds. A hook's fire-and-forget
   POST shouldn't be able to stall on that.
2. **It couples the model to the render thread.** If the table can only
   be mutated while holding the LVGL lock, then the model and the UI are
   entangled by construction, which makes both harder to reason about
   independently.

Instead: the HTTP handler (and the WiFi event callback, which has the
same problem — it runs on the system event task) only ever parses and
pushes a small fixed-size struct onto a FreeRTOS queue, non-blocking
(`xQueueSend(..., 0)`). A single `lv_timer`, firing every 200ms, is the
*only* thing that drains the queue, mutates the session table, and
re-renders. That timer callback already runs with the LVGL lock held —
verified directly against `esp_lvgl_port`'s source
(`lv_timer_handler()` is called from inside `lvgl_port_lock()`) — so
nothing in the render path needs to take the lock itself.

One consequence worth knowing: `status_model.c` (the session table and
state machine) doesn't include `lvgl.h` or `esp_http_server.h` at all.
That's not incidental — it's what makes "only the pump timer touches the
model" a property you can check by reading the includes, not something
you have to trust a comment about.

## Why focus is priority-based, not a rotating carousel

With more than one session active, something has to decide which one's
detail is on the big text in the middle. A rotating carousel seems
obvious, but it breaks the one property this display exists for: reading
it in under a second and getting a real answer. If the "important"
session is only shown one third of the time, the correctness of a glance
depends on *when* you happened to look — which defeats the point.

So: focus is always the session in the single highest-priority state
(`ST_APPROVAL` > `ST_WAITING` > `ST_ERROR` > `ST_STALE` > `ST_TOOL` >
`ST_WORKING` > `ST_IDLE` > `ST_DONE`), full stop. The dots row gives you
the rest of the picture — count and per-session state — without any
time-multiplexing. The only concession to rotation: if two or more
sessions are genuinely tied at the top priority, the focus cycles between
just that tied set every four seconds, because in that specific case
there really is no single right answer — both need you.

## HTTP API

All JSON, no auth (see "Why no auth" below).

### `GET /` — health / discovery

```json
{
  "device": "orrery", "experience": "02-claude-status", "api": 1,
  "ip": "192.168.1.42", "uptime_s": 4821, "sessions": 2,
  "heap_internal_free": 91234, "heap_internal_min": 78012, "rssi": -54
}
```

The two heap fields exist specifically so `docs/networking.md`'s
internal-RAM budget can be re-checked on a board that's been running for
weeks, without a serial cable.

### `POST /event` — the one hooks actually call

```json
{"v": 1, "event": "PreToolUse", "session": "8f3a1c92...", "project": "orrery",
 "tool": "Bash", "detail": "npm run build"}
```

All fields optional except `event` and `session`; unrecognized fields are
ignored (so the host script can be newer than the firmware on the board)
and an unrecognized `event` value is treated as a harmless presence pulse
rather than a hard error, for the same reason. Response:

```json
{"ok": true, "state": "TOOL", "sessions": 2}
```

`state` here is a pure function of the event's shape (see
`status_model_map_event_state()`), not the actual post-application table
state — that mutation happens later, asynchronously, on the next pump
tick. It's still the fastest way to spot a mapping bug from `curl`: send
an event, see what state the firmware thinks it maps to.

Errors: `400` (`bad json` / `missing event` / `missing session`), `413`
(body over 1536 bytes — the device never trusts the host's own
truncation), `503` (`busy`, the event queue is full — losing one status
update is fine, blocking the network task is not).

### `GET /sessions` — debug dump

Full table as a JSON array (id, project, state, tool, detail, elapsed_s,
age_s, is_focus). Not used by the hooks — this exists purely so
multi-session behavior and the TTL rules below can be checked with `curl`
instead of squinting at the panel.

### `POST /clear` — test affordance

Empties the table. Makes manual, repeatable state-by-state testing
possible without power-cycling the board.

### Session lifetime

| Condition | Timeout | Result |
|---|---|---|
| working/running a tool, no update | 120s | -> STALE (still shown, different color) |
| stale | +180s | removed |
| just finished | 8s | -> IDLE |
| idle / waiting / needs-approval / error | 30 min | removed |
| `SessionEnd` received | immediate | removed |

120 seconds for the working->stale transition specifically: a single
`Bash` call can legitimately run for minutes with nothing happening
between `PreToolUse` and `PostToolUse`, so this has to be longer than
"this looks slow" and shorter than "a killed terminal leaves a ghost
spinner up all night." Decaying to a visibly different color rather than
silently removing the entry preserves "what was it doing when it died,"
which a straight removal would throw away.

### Why no auth

This is a LAN device with no secrets and no actuators — worst case
someone else on your network sees your project names and prompt
snippets, or pokes `/clear`. A token would be real friction (configured
on every host, rotated, stored somewhere) for a threat model that doesn't
apply unless you're putting this on a network you don't trust. If you
are, don't — this isn't designed for that.

## Threading summary

```
httpd task ──parse──▶ status_event_t (fixed-size, by value)
net event task ─────▶ │  xQueueSend(..., 0)  -- never blocks
                      ▼
              [ event queue, depth 12 ]
                      │
 LVGL task: lv_timer_handler() ── lock ALREADY held here (verified)
                      ▼
          model_pump_cb (lv_timer, every 200ms)
            drain queue → status_model_apply()
            status_model_tick()   -- TTL sweep
            status_ui_render(&view)
```

`status_ui_render()` itself only restarts an animation (the spin arc, the
approval breathe, and now the mascot) when the driving state actually
changed since the last call — tracked with a small internal "last applied
key" in `apply_state_key()` — so calling it every 200ms doesn't restart a
spinning arc, or a walk cycle, every 200ms.

## Files

```
main/
  main.c            wiring: app_begin -> net_wifi_begin -> the pump timer
  status_types.h     the state enum, session record, wire event, view struct
  status_model.h/.c  session table + state machine -- no LVGL, no HTTP
  status_ui.h/.c     ring, dots, the state-word/sub labels, and wiring the
                      mascot's animation/palette to each state
  mascot.h/.c        the mascot itself -- rig geometry, per-state animation
                      tables, confetti, burn-in drift (see "Why the mascot
                      is nothing but rectangles" above)
  status_server.h/.c esp_http_server routes -- parses, pushes to the model
  wifi_secrets.h.example / wifi_secrets.h (gitignored)
host/
  orrery_claude_hook.py    the hook dispatcher (see docs/claude-hooks.md)
  settings.snippet.json    the block to merge into ~/.claude/settings.json
```
