# Networking

Board-support-level notes for any experience that needs WiFi (currently
just `experiences/02-claude-status`, via the shared `orrery_net`
component). Experience-specific protocol details (the HTTP API, the hook
event mapping) live in `experiences/02-claude-status/README.md`; this file
covers what's true regardless of which experience is using the radio.

## Why the board is the HTTP server, not the client

The obvious alternative -- the board polls a host-side service, or the
host pushes to a cloud relay -- adds a second machine to keep running and
a network hop that doesn't need to exist. The board running the server
and the host POSTing directly to it is simpler, with one real-world
constraint that makes it the *only* workable direction if your host is
WSL2: **WSL2's NAT breaks inbound connections to the host, but outbound
connections from the host work fine.** If the host tried to run the
server, the board could never reach it. Flipping it around -- board
listens, host connects out -- sidesteps the problem entirely, and happens
to also be simpler on native Linux/macOS.

## Credentials

Copy `experiences/02-claude-status/main/wifi_secrets.h.example` to
`wifi_secrets.h` in the same directory and fill in your SSID/password.
That file is gitignored (see `.gitignore`'s `wifi_secrets.h` line) — it's
never committed. `main.c` guards the include with `__has_include` so a
fresh clone fails at compile time with a one-line message instead of a
bare "file not found".

**2.4GHz only.** The ESP32-S3 has no 5GHz radio. A board that sits on
"CONNECTING" forever with no error in the log is, in practice, almost
always this — check your router isn't broadcasting a single 5GHz-only SSID
for the network you're pointing it at.

`orrery_net` stores credentials with `WIFI_STORAGE_RAM`, not
`WIFI_STORAGE_FLASH` — they're re-supplied from `wifi_secrets.h` on every
boot rather than persisted to NVS. Nothing sensitive ends up in flash, and
there's no stale-credential bug across reflashes with different
`wifi_secrets.h` contents.

## mDNS

Not used. `.local` hostname resolution depends on an mDNS resolver on the
querying host (`avahi` on Linux, built-in on macOS) — and **WSL2 has none
by default**, so `orrery.local` simply won't resolve there. Since WSL2 is
this project's primary target, the whole design is built around a plain
IP address instead (the board shows its IP on screen after connecting; see
`experiences/02-claude-status/README.md`). Advertising via the
`espressif/mdns` managed component would be a reasonable Mac/Linux-only
addition later, but isn't included -- it would work for some hosts and
silently not for others, which is worse than a single approach that works
everywhere.

## Static IP

DHCP is the default and works fine until the lease changes -- the router
reboots, the pool churns, or the board is off long enough for the lease to
expire while it's gone. When that happens, the cached address in
`~/.orrery/board` goes stale and every hook POST fails silently (see
`docs/claude-hooks.md`'s troubleshooting section); the only symptom is a
panel that stopped updating.

`orrery_net`'s `net_wifi_begin()` takes an optional `net_static_ip_t *`. Set
`WIFI_STATIC_IP`/`WIFI_STATIC_GATEWAY`/`WIFI_STATIC_NETMASK` (and optionally
`WIFI_STATIC_DNS`) in `wifi_secrets.h` -- see the commented-out block in
`wifi_secrets.h.example` -- and the board configures that address instead of
running a DHCP client. Leave them unset and nothing changes.

Two things worth knowing before using it:

- **Pick an address outside your router's DHCP pool.** If the pool can also
  hand out the same address, you get an intermittent conflict with whatever
  device the router double-assigned it to. The pool range is usually shown
  on the router's LAN/DHCP settings page.
- **It's per-network.** Moving the board to a different WiFi means editing
  `wifi_secrets.h` and reflashing, since the gateway/netmask are specific to
  the old network.

A **DHCP reservation on the router** is the equivalent fix without a
firmware change -- the board already sets DHCP hostname `"orrery"`
(`main.c`'s `net_wifi_begin()` call), so it's identifiable in the router's
client list to reserve against. Either approach solves the same problem;
the static-IP option exists for routers that don't offer reservations, or
when you'd rather the address live in the repo than in router config.

## Internal RAM budget

This is the risk worth understanding before adding WiFi to *any* future
experience that shares `orrery_bsp`'s display setup, not just this one.

The LVGL draw buffer (`common/components/orrery_bsp/display.c`) is
466×155 pixels × 2 bytes/px = **144,460 bytes**, and it lives in internal
DMA RAM on purpose (`buff_spiram = false` in `lvgl_port_display_cfg_t`) —
QSPI flush DMA needs internal RAM, and this size was already tuned once
for render-pass overhead (see the comment above `LVGL_BUFFER_HEIGHT` in
`display.c`).

**Measured on real hardware** (a Waveshare `ESP32-S3-Touch-AMOLED-1.43`,
V2 panel, this exact firmware, `heap_caps_get_free_size`/
`heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)` logged at the three
checkpoints in `main.c`):

| Checkpoint | free | min |
|---|---|---|
| after `app_begin()` (display + LVGL up) | 148,191 B | 148,143 B |
| after `net_wifi_begin()` (`esp_wifi_init`, before association) | 80,999 B | 79,595 B |
| after first `GOT_IP` (association's peak has passed) | 54,031 B | 51,423 B |
| steady state, ~40s uptime, 2 test sessions posted via `/event` | 58,711 B | 46,451 B |

So: **it fits, with roughly 46KB of internal RAM to spare** — tighter
than an earlier back-of-envelope estimate for this budget (which had
assumed ~253KB free after `app_begin()`, not the ~148KB actually
available; the difference is everything else LVGL/FreeRTOS/heap_init
already claim by that point that a component-level DIRAM tally doesn't
show). The board is stable at this margin over more than a few minutes of
exercising the API (`/event`, `/sessions`, an oversize-payload `413`
rejection, `/clear`) with no observed drop in `heap_internal_min` — but
46KB is close enough to the edge that it's worth re-checking
`heap_internal_min` via `GET /` after any change that adds allocations
(a new HTTP route, a bigger request buffer, an added managed component),
rather than assuming the margin holds.

The breakdown below is what *should* cost what, for orientation when
something changes — but treat the measured numbers above as ground
truth over this table, not the other way around. Bringing up `esp_wifi` +
lwIP + `esp_http_server` + cJSON costs internal RAM: WiFi's static RX
buffers are DMA and must stay internal; the httpd task stack is pinned
internal by `HTTPD_DEFAULT_CONFIG()`'s `task_caps`. Cheapest items first
up the ladder in `experiences/02-claude-status/sdkconfig.defaults`
(already applied — the measured numbers above are *with* these on):

| Item | Internal RAM |
|---|---|
| WiFi static RX buffers (DMA, must be internal) | ~16 KB |
| WiFi dynamic RX/TX buffers | ~25-40 KB |
| WiFi mgmt sbuf + control structs + task stacks | ~20 KB |
| WPA supplicant (transient, during association only) | ~15 KB peak |
| lwIP + esp_netif + DHCP + TCP PCBs | ~20 KB |
| tcpip task stack | 3 KB |
| httpd stack (6144B, internal) + per-socket scratch | ~10 KB |
| **Total** | **~110-125 KB peak** |

This table is the estimate that motivated turning the mitigations below on
by default; the "Measured on real hardware" table above is the actual
answer, and it's noticeably tighter than this estimate predicted (~46KB
real headroom vs. ~130KB estimated) — everything else already running by
the time WiFi starts (LVGL, heap_init's own bookkeeping, FreeRTOS) claims
more of the ~253KB nominal internal DRAM than a component-by-component
guess accounted for. It still fits, and stayed stable across a short
soak, but there isn't slack to be casual about.

`experiences/02-claude-status/main.c` logs
`heap_caps_get_free_size(MALLOC_CAP_INTERNAL)` and
`heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)` at three
checkpoints (after `app_begin()`, after `net_wifi_begin()`, after the
first successful `GOT_IP`), and the running board's `GET /` HTTP endpoint
reports the same two numbers live — so the question can be re-checked on
a board that's been running for weeks, without a serial cable. If you add
anything that allocates more internal RAM (a new HTTP route, a bigger
request buffer, another managed component), re-check `heap_internal_min`
rather than assuming the ~46KB margin still holds.

### If it doesn't fit

Symptoms: `esp_wifi_init()` returns `ESP_ERR_NO_MEM`, or the log shows
`Malloc failed` during association, or `lvgl_port_add_disp()` starts
failing once WiFi is added. Apply these in order — cheapest and lowest
cost-to-behavior first, already applied by default in
`experiences/02-claude-status/sdkconfig.defaults`:

1. **`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`** — routes WiFi/lwIP's
   *dynamic* buffers to PSRAM instead of internal RAM. Frees ~25-40KB for
   zero visual cost; this is the biggest lever and is already on by
   default for this experience. It does not move the *static* DMA RX
   buffers, which must stay internal regardless.
2. Shrink WiFi buffer counts
   (`CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM`,
   `CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM/TX_BUFFER_NUM`,
   `CONFIG_ESP_WIFI_RX_BA_WIN`, `CONFIG_ESP_WIFI_MGMT_SBUF_NUM`) — costs
   throughput, which is irrelevant here (our entire traffic is a few
   hundred-byte POSTs a minute). Already tuned down in this experience's
   `sdkconfig.defaults`.
3. `CONFIG_ESP_WIFI_IRAM_OPT=n` / `CONFIG_ESP_WIFI_RX_IRAM_OPT=n` —
   returns ~23KB of IRAM to the DRAM heap on the ESP32-S3's unified SRAM.
   Costs some WiFi RX/TX hot-path performance by running from flash cache
   instead; again irrelevant at this traffic level.
4. **Only then**, shrink the LVGL draw buffer itself
   (`LVGL_BUFFER_HEIGHT` in `common/components/orrery_bsp/display.c`).
   Going from a 1/3-screen buffer to 1/4-screen frees ~36KB at the cost
   of one extra flush pass per frame — small but real, since
   `display.c`'s own comments document that per-pass overhead is what
   hurt at the original 1/12-screen size this was tuned away from. If
   more than one networked experience ends up needing this, it's worth
   promoting to a `Kconfig` option on `orrery_bsp` (e.g.
   `ORRERY_LVGL_BUFFER_DIVISOR`) rather than hand-editing the shared file
   per experience.
5. **Last resort, avoid if possible**: `buff_spiram = true` on the LVGL
   display config. Moves the whole draw buffer to PSRAM, which works but
   adds flush latency over QSPI DMA — this exact path was already tuned
   once (see `display.c`'s comments), so revisiting it should be a
   deliberate, measured decision, not a quick fix.

**Do not** move the httpd or LVGL task stacks to PSRAM to save internal
RAM — task stacks in PSRAM break any code path that runs with the flash
cache disabled (e.g. inside a flash-write critical section), which is a
much worse class of bug than a tight RAM budget.

## Flash partition size

The board-wide default (`common/sdkconfig.defaults`) doesn't set a
partition table, which means ESP-IDF's own default,
`CONFIG_PARTITION_TABLE_SINGLE_APP` — a 1MB factory partition. That's
enough for `01-breathing-ring` (579,568 bytes) but not for anything that
adds `esp_wifi` + lwIP + `esp_http_server` + cJSON — measured at 1.14MB
for `02-claude-status`. Any new networked experience needs
`CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y` (1500K) in its own
`sdkconfig.defaults`, the same way `02-claude-status` does. Forgetting
this produces an "image size exceeds partition size" build failure that
points at flash layout rather than at "you added WiFi."
