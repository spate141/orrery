# Claude Code hooks -> the board

How to wire your Claude Code sessions to `experiences/02-claude-status`,
once the board is flashed and connected to WiFi. See that experience's
README for what the display actually shows and why; this doc covers the
host-side setup and the hooks configuration itself.

## Prerequisites

- The board flashed and connected — watch its screen for a `READY` card
  showing its IP address, or check the serial log
  (`idf.py -p /dev/ttyACM0 monitor`) for a `net: got ip: ...` line.
- Python 3 on the host (already required to run Claude Code's own
  tooling on every platform this targets — no extra dependency).

## 1. Point the host at the board

```bash
python3 experiences/02-claude-status/host/orrery_claude_hook.py --set-board 192.168.1.42
```

This probes `GET /` on that address, confirms it's actually an orrery
board (not some other device that happens to answer on port 80), and
saves it to `~/.orrery/board`. If the DHCP lease ever changes and you've
lost track of the IP:

```bash
python3 experiences/02-claude-status/host/orrery_claude_hook.py --scan
```

scans your host's local /24 for a board (this works from WSL2 because
*outbound* connections through its NAT are fine — it's only inbound
that's broken, which is exactly why the board runs the server and not
the host; see `docs/networking.md`). A DHCP reservation for the board's
MAC address on your router avoids needing this more than once — or
configure a static IP in `wifi_secrets.h` so the address never changes
in the first place (see `docs/networking.md`'s "Static IP" section);
either way, `--set-board` then becomes a one-time step.

You can override the configured board per-shell with `$ORRERY_BOARD`
(takes priority over `~/.orrery/board`) — handy if you have more than one
board or want to point at a bench unit temporarily.

## 2. Try it without touching Claude Code yet

```bash
python3 experiences/02-claude-status/host/orrery_claude_hook.py --test
```

Walks the board through SessionStart -> UserPromptSubmit -> PreToolUse ->
PermissionRequest -> Stop, two seconds apart, so you can watch every color
and animation on the physical panel before wiring anything live.

## 3. Install the hooks

Merge the contents of
`experiences/02-claude-status/host/settings.snippet.json` into
`~/.claude/settings.json` (or a project's `.claude/settings.json`, if you
only want this for one project — but `~/.claude/settings.json` is the
natural home, since the board is a personal device, not project state).
Hooks are **additive across scopes**: if you already have other hooks
configured, merge the `"hooks"` object rather than replacing it.

Before pasting, replace every `$H` in the snippet with the **absolute**
path to the script, e.g.:

```
/mnt/d/orrery/experiences/02-claude-status/host/orrery_claude_hook.py
```

It has to be absolute: `${CLAUDE_PROJECT_DIR}` isn't usable here, because
this hook is meant to apply globally while the script itself lives inside
the orrery repo, which is a different project from whatever you're
actually working on.

The snippet wires eight events:

| Event | Why |
|---|---|
| `SessionStart` | board learns a new session exists |
| `UserPromptSubmit` | -> WORKING |
| `PreToolUse` | -> TOOL, with the tool name/detail |
| `PostToolUse` | back to WORKING, tool cleared |
| `PermissionRequest` | -> APPROVAL (skipped by Claude Code in auto permission mode — see below) |
| `Notification` | catches `permission_prompt` (fallback for the above) and `idle_prompt` (-> WAITING) |
| `Stop` | -> DONE (or ERROR on an abnormal `stop_reason`) |
| `SessionEnd` | session removed from the board |

`PermissionRequest` and `Notification`/`permission_prompt` are both
hooked deliberately: `PermissionRequest` carries more structured detail,
but Claude Code skips it entirely in auto permission mode, so
`Notification` is the fallback that still fires there. Both can end up
firing for the same approval — the board's event->state mapping is
idempotent (setting the same state twice doesn't reset `state_since_us`,
the per-session clock the model tracks internally), so double-firing is
harmless.

Every hook uses `"async": true`. This is the one setting that makes the
whole thing safe to install: without it, a board that's powered off,
unreachable, or mid-reboot would add its connection timeout to *every
single tool call* Claude Code makes. With it, a dead board costs nothing
— worst case is a stale display.

## Why the host script is silent, and what that means for you

`experiences/02-claude-status/host/orrery_claude_hook.py`, run with no
arguments (exactly what the hooks above do), never prints anything to
stdout and always exits 0, no matter what goes wrong internally.

This isn't a style choice: **`UserPromptSubmit`'s stdout is injected
directly into Claude's context**, and a non-zero exit from it blocks your
prompt outright. A stray `print()` or an uncaught exception in a
naively-written hook script would either silently pollute every message
you send to Claude, or stop you from sending messages at all. Given that,
the script wraps hook mode in a blanket `try/except BaseException` and
guarantees silence and a zero exit on every path — a status light that
can interfere with talking to Claude is worse than no status light.

**Practical consequence**: if the board seems to have stopped updating,
this script will never tell you why on its own. Debug with:

```bash
ORRERY_DEBUG=1 python3 experiences/02-claude-status/host/orrery_claude_hook.py --probe
```

or feed it a captured hook payload directly and watch stderr:

```bash
echo '{"hook_event_name":"PreToolUse","session_id":"abc123","cwd":"/mnt/d/orrery","tool_name":"Bash","tool_input":{"command":"ls"}}' \
  | ORRERY_DEBUG=1 python3 experiences/02-claude-status/host/orrery_claude_hook.py
```

`ORRERY_DEBUG=1` only adds stderr output — it never adds anything to
stdout, so it's safe to leave the hooks pointed at the same script while
debugging.

## Troubleshooting

- **Board stuck on "CONNECTING"** — almost always a 2.4GHz-only board
  pointed at a 5GHz-only SSID (the ESP32-S3 has no 5GHz radio). See
  `docs/networking.md`.
- **`--scan` finds nothing** — client isolation on the WiFi AP (common on
  guest networks and some mesh systems) blocks device-to-device traffic
  even though both are on the same SSID; try a non-guest network, or a
  wired connection from the host if your setup allows it.
- **The board's IP changed and hooks silently do nothing** — re-run
  `--set-board` (or `--scan` first if you don't know the new IP), or set
  a DHCP reservation on your router — or a static IP in `wifi_secrets.h`
  (`docs/networking.md`) — so this stops happening.
- **The board rebooted** (power cycle, crash, OTA — not applicable
  today, but worth knowing) — sessions are held in RAM only; on reboot
  the session table is empty and repopulates from whatever hooks fire
  next. Nothing needs re-configuring on the host side.

## Uninstalling

Delete the block from `~/.claude/settings.json`. Nothing else on the host
is touched by this setup beyond `~/.orrery/board`, which you can remove
too (`rm -rf ~/.orrery`) if you want no trace left.
