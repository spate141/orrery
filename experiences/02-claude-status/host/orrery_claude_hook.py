#!/usr/bin/env python3
"""Claude Code -> orrery board status hook dispatcher.

Installed as the command for every Claude Code hook event (see
settings.snippet.json in this directory). With no arguments, reads one
hook JSON payload on stdin, extracts a small set of fields, and POSTs
them to the orrery board running experiences/02-claude-status. Every exit
path in that mode is silent on stdout and exits 0 -- see "Why silence is
non-negotiable" below.

Subcommands (for interactive setup/debugging -- never invoked by Claude
Code itself, which always runs this with no arguments):
    --probe                  GET / on the configured board, pretty-printed.
    --set-board <ip-or-url>  Probe, then save as the configured board.
    --test                   Walk every state on the board with synthetic events.
    --scan                   Probe every host on the local /24 for the board.

Configuration: the board's address is NOT stored in this repo -- it's
machine-local, not project state. Resolution order:
    1. $ORRERY_BOARD environment variable
    2. ~/.orrery/board (one line, written by --set-board)
    3. give up -- silently in hook mode; the subcommands above print an
       error instead.

Dependencies: Python 3 stdlib only. Not curl+jq: jq isn't installed by
default on macOS or Ubuntu, and tool_input is unbounded in size (a Write
of a large file becomes a large tool_input) -- the board must never see
more than ~1.5KB, so truncation has to happen before the wire, which
means parsing JSON on the host regardless. Given that, one dependency
(python3, already required to run Claude Code's own tooling on every
platform this targets) beats two (jq + curl).

Why silence is non-negotiable in hook mode:
    Claude Code injects UserPromptSubmit's stdout into the conversation
    context. A stray print() or an uncaught traceback here would silently
    pollute every prompt sent afterwards -- the single most dangerous
    failure mode this script could have. A non-zero exit from
    UserPromptSubmit also blocks the prompt outright. A status light that
    can interfere with talking to Claude is worse than no status light,
    so hook mode is wrapped in a blanket try/except and every path exits
    0 with nothing on stdout. Set ORRERY_DEBUG=1 to get diagnostics on
    stderr instead.
"""

import ipaddress
import json
import os
import socket
import sys
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from urllib.parse import urlparse

CONFIG_PATH = os.path.expanduser("~/.orrery/board")
REQUEST_TIMEOUT_S = 0.8  # hook mode: bounded even though "async": true already means this can never block Claude Code
PROBE_TIMEOUT_S = 2.0
SCAN_TIMEOUT_S = 0.15

DEBUG = os.environ.get("ORRERY_DEBUG") == "1"


def debug(msg):
    if DEBUG:
        print(msg, file=sys.stderr)


def normalize_board(value):
    value = (value or "").strip()
    if not value:
        return None
    if not value.startswith("http://") and not value.startswith("https://"):
        value = "http://" + value
    return value.rstrip("/")


def resolve_board():
    env = os.environ.get("ORRERY_BOARD")
    if env:
        return normalize_board(env)
    try:
        with open(CONFIG_PATH, "r") as f:
            return normalize_board(f.read())
    except OSError:
        return None


def http_get_json(base, path, timeout):
    req = urllib.request.Request(base + path, method="GET")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8", "replace"))


def http_post_json(base, path, payload, timeout):
    body = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(
        base + path,
        data=body,
        method="POST",
        headers={"Content-Type": "application/json"},
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8", "replace"))


# --- sanitization / extraction --------------------------------------------


def sanitize(text, max_len):
    if not text:
        return ""
    # Collapse whitespace runs, then map everything outside printable
    # ASCII to '?'. LVGL's compiled-in Montserrat fonts have no emoji or
    # CJK glyphs, and a truncated multi-byte UTF-8 sequence could walk
    # LVGL's decoder off the end of a string. ASCII-izing first also
    # makes byte truncation and character truncation the same operation.
    text = " ".join(text.split())
    text = "".join(c if 0x20 <= ord(c) <= 0x7E else "?" for c in text)
    return text[:max_len]


def basename(path):
    if not path:
        return ""
    return os.path.basename(path.rstrip("/")) or "/"


def extract_detail(tool_name, tool_input, user_prompt):
    if user_prompt is not None:
        return user_prompt
    if not isinstance(tool_input, dict):
        return ""
    if tool_name == "Bash":
        return tool_input.get("command", "")
    if tool_name in ("Read", "Write", "Edit", "NotebookEdit"):
        return basename(tool_input.get("file_path", ""))
    if tool_name in ("Glob", "Grep"):
        pattern = tool_input.get("pattern", "")
        path = tool_input.get("path")
        return f"{pattern} in {basename(path)}" if path else pattern
    if tool_name == "Task":
        return tool_input.get("description") or tool_input.get("subagent_type", "")
    if tool_name in ("WebFetch", "WebSearch"):
        url = tool_input.get("url", "")
        if url:
            try:
                return urlparse(url).netloc or url
            except ValueError:
                return url
        return tool_input.get("query", "")
    if tool_name == "TodoWrite":
        return ""
    # Fallback for a tool we don't special-case: hook payload shapes are
    # per-tool and undocumented in the stable sense, so degrade to
    # something rather than raising.
    for v in tool_input.values():
        if isinstance(v, str) and 0 < len(v) < 200:
            return v
    return ""


# Events this script forwards. Anything else Claude Code might add later
# (PreCompact, SubagentStart, ...) is silently ignored rather than
# erroring -- see build_payload().
FORWARDED_EVENTS = {
    "SessionStart",
    "UserPromptSubmit",
    "PreToolUse",
    "PostToolUse",
    "PermissionRequest",
    "Notification",
    "Stop",
    "SessionEnd",
}


def build_payload(hook_json):
    event = hook_json.get("hook_event_name")
    if event not in FORWARDED_EVENTS:
        return None

    cwd = hook_json.get("cwd", "") or ""
    tool_name = hook_json.get("tool_name", "") or ""
    tool_input = hook_json.get("tool_input")

    payload = {
        "v": 1,
        "event": event,
        "session": sanitize(hook_json.get("session_id", "") or "", 64),
        "project": sanitize(basename(cwd), 24),
    }

    if event in ("PreToolUse", "PostToolUse", "PermissionRequest"):
        payload["tool"] = sanitize(tool_name, 16)
        payload["detail"] = sanitize(extract_detail(tool_name, tool_input, None), 72)
    elif event == "UserPromptSubmit":
        payload["detail"] = sanitize(hook_json.get("user_prompt", "") or "", 72)
    elif event == "Notification":
        payload["notif"] = sanitize(hook_json.get("notification_type", "") or "", 24)
    elif event == "Stop":
        payload["stop_reason"] = sanitize(hook_json.get("stop_reason", "") or "", 24)
    elif event == "SessionStart":
        payload["source"] = sanitize(hook_json.get("source", "") or "", 16)

    return payload


def run_hook_mode():
    try:
        raw = sys.stdin.read()
        hook_json = json.loads(raw)
        payload = build_payload(hook_json)
        if payload is None:
            debug(f"ignoring unmapped event: {hook_json.get('hook_event_name')}")
            return
        board = resolve_board()
        if not board:
            debug("no board configured (set $ORRERY_BOARD or run --set-board)")
            return
        http_post_json(board, "/event", payload, REQUEST_TIMEOUT_S)
        debug(f"posted {payload['event']} for session {payload['session']}")
    except BaseException as exc:  # yes, BaseException -- see module docstring
        debug(f"hook mode error (suppressed): {exc!r}")


# --- interactive subcommands ------------------------------------------------


def cmd_probe(argv):
    del argv
    board = resolve_board()
    if not board:
        print("no board configured. Run --set-board <ip> first, or set $ORRERY_BOARD.", file=sys.stderr)
        sys.exit(1)
    try:
        info = http_get_json(board, "/", PROBE_TIMEOUT_S)
    except OSError as exc:
        print(f"probe failed against {board}: {exc}", file=sys.stderr)
        sys.exit(1)
    print(json.dumps(info, indent=2))


def cmd_set_board(argv):
    if not argv:
        print("usage: orrery_claude_hook.py --set-board <ip-or-url> [--force]", file=sys.stderr)
        sys.exit(1)
    board = normalize_board(argv[0])
    force = "--force" in argv[1:]
    if not force:
        try:
            info = http_get_json(board, "/", PROBE_TIMEOUT_S)
        except OSError as exc:
            print(f"probe of {board} failed ({exc}); not saving. Use --force to save anyway.", file=sys.stderr)
            sys.exit(1)
        if info.get("device") != "orrery":
            print(f"{board} responded but doesn't look like an orrery board: {info}", file=sys.stderr)
            sys.exit(1)
        print(
            f"found it: {info.get('experience')}, {info.get('sessions')} session(s), "
            f"uptime {info.get('uptime_s')}s"
        )
    os.makedirs(os.path.dirname(CONFIG_PATH), exist_ok=True)
    with open(CONFIG_PATH, "w") as f:
        f.write(board + "\n")
    print(f"saved {board} to {CONFIG_PATH}")


def cmd_test(argv):
    del argv
    board = resolve_board()
    if not board:
        print("no board configured. Run --set-board <ip> first.", file=sys.stderr)
        sys.exit(1)

    session = "test-session"
    sequence = [
        {"event": "SessionStart", "session": session, "project": "orrery-test", "source": "startup"},
        {"event": "UserPromptSubmit", "session": session, "project": "orrery-test", "detail": "fix the flaky test"},
        {
            "event": "PreToolUse",
            "session": session,
            "project": "orrery-test",
            "tool": "Bash",
            "detail": "npm run build",
        },
        {
            "event": "PermissionRequest",
            "session": session,
            "project": "orrery-test",
            "tool": "Bash",
            "detail": "rm -rf dist",
        },
        {"event": "Stop", "session": session, "project": "orrery-test", "stop_reason": "end_turn"},
    ]
    for payload in sequence:
        payload.setdefault("v", 1)
        try:
            resp = http_post_json(board, "/event", payload, PROBE_TIMEOUT_S)
        except OSError as exc:
            print(f"POST {payload['event']} failed: {exc}", file=sys.stderr)
            sys.exit(1)
        print(f"{payload['event']:<20} -> {resp}")
        time.sleep(2)
    print("done -- watch the board for each state; it should settle DONE -> IDLE after a few seconds.")


def _probe_one(ip):
    try:
        info = http_get_json(f"http://{ip}", "/", SCAN_TIMEOUT_S)
        if info.get("device") == "orrery":
            return ip, info
    except OSError:
        pass
    return None


def cmd_scan(argv):
    del argv
    # This works from WSL2 precisely because outbound connections through
    # its NAT are fine -- it's inbound that WSL2 breaks, which is exactly
    # why the board is the HTTP server and the host is the client here.
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            s.connect(("8.8.8.8", 80))  # no packet actually sent (UDP)
            local_ip = s.getsockname()[0]
        finally:
            s.close()
    except OSError as exc:
        print(f"couldn't determine local IP: {exc}", file=sys.stderr)
        sys.exit(1)

    net = ipaddress.ip_network(local_ip + "/24", strict=False)
    print(f"scanning {net} for an orrery board (this can take a few seconds)...")
    found = []
    with ThreadPoolExecutor(max_workers=32) as pool:
        for result in pool.map(_probe_one, [str(ip) for ip in net.hosts()]):
            if result:
                found.append(result)

    if not found:
        print("no orrery board found on this subnet.", file=sys.stderr)
        sys.exit(1)
    for ip, info in found:
        print(f"{ip}  {info.get('experience')}  {info.get('sessions')} session(s)")


def main():
    argv = sys.argv[1:]
    if not argv:
        run_hook_mode()
        return
    cmd, rest = argv[0], argv[1:]
    if cmd == "--probe":
        cmd_probe(rest)
    elif cmd == "--set-board":
        cmd_set_board(rest)
    elif cmd == "--test":
        cmd_test(rest)
    elif cmd == "--scan":
        cmd_scan(rest)
    else:
        print(f"unknown option: {cmd}\n", file=sys.stderr)
        print(__doc__, file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
