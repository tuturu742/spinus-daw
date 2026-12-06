#!/usr/bin/env bash
# A Windows plugin that stops answering, in a separate process.
#
# Checks that Spinus goes on when a Windows plugin's Wine program stops answering while that plugin runs in
# a separate process: Spinus should give up on the plugin after its wait (60 seconds while it loads) and
# finish, instead of waiting for ever. The check renders a saved project with every Windows plugin in a
# separate process (for this run only; your settings are not changed), and pauses the first Wine program
# that this Spinus starts. It touches only the Spinus it starts itself and what that Spinus starts: a Spinus
# you have open, and its plugins, are left alone.
#
# Needs a saved project that uses at least one Windows plugin and is not open in Spinus right now.
#
# Usage: tools/owner-checks/windows-plugin-stops-answering.sh [--flatpak] <project folder>
#   --flatpak   use the installed Flatpak instead of `spinus` (or the program named in $SPINUS)
# Paste the whole output into the issue or pull request that asked for it.

set -u
if [ "${1:-}" = "--flatpak" ]; then
    run=(flatpak run --env=SPINUS_WINDOWS_PLUGINS_SEPARATE=1 io.github.tuturu742.spinus)
    shift
else
    run=(env SPINUS_WINDOWS_PLUGINS_SEPARATE=1 "${SPINUS:-spinus}")
fi
project=${1:-}
[ -d "$project" ] || { echo "Usage: $0 [--flatpak] <project folder>"; exit 1; }

# In /tmp, which the Flatpak shares.
scratch=$(mktemp -d /tmp/spinus-silent-plugin.XXXXXX)
trap 'rm -rf "$scratch"' EXIT

# Every process this one started, and theirs.
started_by() {
    local child
    for child in $(pgrep -P "$1"); do
        echo "$child"
        started_by "$child"
    done
}

echo "== Rendering $project with Windows plugins in a separate process"
"${run[@]}" --render "$project" --out "$scratch/out.wav" > "$scratch/output.txt" 2>&1 &
spinus=$!

host=""
for _ in $(seq 1 600); do
    kill -0 "$spinus" 2>/dev/null || break
    for process in $(started_by "$spinus"); do
        if grep -q "yabridge-host" "/proc/$process/comm" 2>/dev/null; then
            host=$process
            break 2
        fi
    done
    sleep 0.05
done
if [ -z "$host" ]; then
    wait "$spinus"
    echo "No Windows plugin was started: does this project use one? Spinus said:"
    tail -n 5 "$scratch/output.txt" | cut -c1-600
    exit 1
fi

echo "== Pausing the plugin's Wine program (process $host): it stops answering now"
kill -STOP "$host"
began=$(date +%s)
came_back=no
for _ in $(seq 1 1500); do
    if ! kill -0 "$spinus" 2>/dev/null; then
        came_back=yes
        break
    fi
    sleep 0.1
done
took=$(($(date +%s) - began))

if [ "$came_back" = yes ]; then
    wait "$spinus"
    echo "== Spinus finished after $took seconds (exit code $?). It said:"
    grep -v "Wine STDERR" "$scratch/output.txt" | tail -n 6 | cut -c1-900
    if kill -0 "$host" 2>/dev/null; then
        echo "The paused Wine program is still there (Spinus should have ended it); ending it now."
        kill -CONT "$host" 2>/dev/null
        kill -KILL "$host" 2>/dev/null
    else
        echo "The paused Wine program was ended by Spinus."
    fi
    echo
    echo "Expected: finished after about 60 seconds, and what Spinus said names the plugin that did not"
    echo "answer (\"did not answer while it loaded\" or \"stopped answering\")."
else
    echo "== FAILED: Spinus was still waiting after $took seconds. Ending what this check started."
    kill -CONT "$host" 2>/dev/null
    for process in $(started_by "$spinus"); do kill -KILL "$process" 2>/dev/null; done
    kill -KILL "$spinus" 2>/dev/null
    exit 1
fi
