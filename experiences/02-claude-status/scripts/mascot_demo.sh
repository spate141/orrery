#!/usr/bin/env bash
# Interactive menu for driving every mascot state on a flashed board, so
# you can watch each animation live without a Claude Code session running.
# Same POST /event shape host/orrery_claude_hook.py uses -- see this
# experience's README, "HTTP API", for the full field/error reference.
#
# Usage:
#   scripts/mascot_demo.sh                # board from ~/.orrery/board
#   scripts/mascot_demo.sh 192.168.1.42   # or pass an IP/host explicitly
#
# Two states this can't reach: STALE needs a PreToolUse left alone for
# 2 minutes (see status_model.c's STATUS_TOOL_STALE_US), and WiFi lost
# needs the AP switched off.

set -euo pipefail

BOARD_FILE="$HOME/.orrery/board"
SESSION="mascot-demo"

if [[ "${1:-}" != "" ]]; then
    BOARD="$1"
elif [[ -f "$BOARD_FILE" ]]; then
    BOARD="$(cat "$BOARD_FILE")"
else
    echo "No board address given and $BOARD_FILE doesn't exist." >&2
    echo "Usage: $0 [board-ip-or-url]" >&2
    exit 1
fi
BOARD="${BOARD#http://}"
BOARD="${BOARD%/}"

post() {
    curl -s -m 5 -X POST "http://$BOARD/event" \
        -H 'Content-Type: application/json' -d "$1"
    echo
}

walk()      { post "{\"v\":1,\"event\":\"UserPromptSubmit\",\"session\":\"$SESSION\",\"project\":\"mascot-demo\"}"; }
fiddle()    { post "{\"v\":1,\"event\":\"PreToolUse\",\"session\":\"$SESSION\",\"tool\":\"Bash\",\"detail\":\"npm run build\"}"; }
ask()       { post "{\"v\":1,\"event\":\"PermissionRequest\",\"session\":\"$SESSION\",\"tool\":\"Bash\",\"detail\":\"rm -rf dist\"}"; }
look()      { post "{\"v\":1,\"event\":\"Notification\",\"session\":\"$SESSION\",\"notif\":\"idle_prompt\"}"; }
celebrate() { post "{\"v\":1,\"event\":\"Stop\",\"session\":\"$SESSION\",\"stop_reason\":\"end_turn\"}"; }
sad()       { post "{\"v\":1,\"event\":\"Stop\",\"session\":\"$SESSION\",\"stop_reason\":\"max_tokens\"}"; }
second()    { post "{\"v\":1,\"event\":\"PreToolUse\",\"session\":\"${SESSION}-2\",\"project\":\"other\",\"tool\":\"Read\"}"; }
clear_all() { curl -s -m 5 -X POST "http://$BOARD/clear"; echo; }
sessions()  { curl -s -m 5 "http://$BOARD/sessions"; echo; }
health()    { curl -s -m 5 "http://$BOARD/"; echo; }

usage() {
    cat <<EOF
Board: $BOARD

  1) walk       WORKING   -- mascot walks in place
  2) fiddle     TOOL      -- holds a cyan prop, ring spins fast
  3) ask        APPROVAL  -- one hand raised, panel breathes
  4) look       WAITING   -- looks around, blinks, ring spins slow
  5) celebrate  DONE      -- stomp + confetti x2, then settles (holds ~8s)
  6) sad        ERROR     -- droops
  7) second     add a second session (see the dots row)
  8) sessions   dump the live session table
  9) health     dump GET / (heap, uptime, rssi)
  0) clear      wipe all sessions, back to the idle mascot
  q) quit
EOF
}

if [[ $# -gt 1 ]]; then
    echo "Usage: $0 [board-ip-or-url]" >&2
    exit 1
fi

echo "Driving mascot states on http://$BOARD -- watch the panel."
usage
while true; do
    read -rp $'\n> ' choice
    case "$choice" in
        1|walk) walk ;;
        2|fiddle) fiddle ;;
        3|ask) ask ;;
        4|look) look ;;
        5|celebrate) celebrate ;;
        6|sad) sad ;;
        7|second) second ;;
        8|sessions) sessions ;;
        9|health) health ;;
        0|clear) clear_all ;;
        q|quit|exit) break ;;
        h|help|"") usage ;;
        *) echo "unknown choice: $choice (h for help)" ;;
    esac
done
