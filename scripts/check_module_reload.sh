#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Checks that a tools build reloads a game module library while the game
# runs: starts the consumer runner (tests/consumer/module_game/), which
# loads ConsumerGameplay, waits until its module is installed, copies the
# library's second build (next/, whose turning behaviour turns at speed 2)
# over the library's file, as a rebuild would, and checks the log shows
# the reload, the second build's code running, the turning angle kept, and
# a clean exit.
#
#   scripts/check_module_reload.sh <module_game directory> [launcher...] -- [runner arguments...]
#
# e.g. scripts/check_module_reload.sh build-consumer/bin/module_game xvfb-run -a -- --backend vulkan

set -euo pipefail

if [ $# -lt 1 ]; then
    echo "usage: $0 <module_game directory> [launcher...] -- [runner arguments...]" >&2
    exit 2
fi
directory="$1"
shift
launcher=()
while [ $# -gt 0 ] && [ "$1" != "--" ]; do
    launcher+=("$1")
    shift
done
if [ $# -gt 0 ]; then
    shift
fi
arguments=("$@")

case "$(uname -s)" in
    Linux) runner="${directory}/alpha_consumer_runner"; library="ConsumerGameplay.so" ;;
    Darwin) runner="${directory}/alpha_consumer_runner"; library="ConsumerGameplay.dylib" ;;
    *) runner="${directory}/alpha_consumer_runner.exe"; library="ConsumerGameplay.dll" ;;
esac
test -f "${directory}/${library}"
test -f "${directory}/next/${library}"

log="$(mktemp)"
trap 'rm -f "${log}"' EXIT

# Waits up to $2 seconds for the log to show the extended regular
# expression $1, failing if the runner exits first.
wait_for() {
    local pattern="$1" seconds="$2"
    for _ in $(seq $((seconds * 4))); do
        if grep -Eq -- "${pattern}" "${log}"; then
            return 0
        fi
        if ! kill -0 "${pid}" 2>/dev/null; then
            break
        fi
        sleep 0.25
    done
    grep -Eq -- "${pattern}" "${log}" && return 0
    echo "The log never showed '${pattern}':" >&2
    cat "${log}" >&2
    return 1
}

${launcher[@]+"${launcher[@]}"} "${runner}" ${arguments[@]+"${arguments[@]}"} --width 640 --height 360 --frames 1500 --fail-on-error \
    > "${log}" 2>&1 &
pid=$!

wait_for "Installing game module: consumer_native" 180
wait_for "consumer turn: speed 1" 60
# Let it turn a while, then rebuild.
sleep 3
cp "${directory}/next/${library}" "${directory}/${library}"
wait_for "Module library 'ConsumerGameplay' reloaded" 120
wait_for "consumer turn: speed 2" 30

status=0
wait "${pid}" || status=$?
grep -E "Module library|consumer turn" "${log}"
if [ "${status}" -ne 0 ]; then
    echo "The runner exited with ${status}:" >&2
    cat "${log}" >&2
    exit 1
fi
# The angle the first build reached came through the reload.
angle="$(grep -Eo 'consumer turn: speed 2, angle [0-9.]+' "${log}" | head -1 | awk '{print $NF}')"
if ! awk -v angle="${angle}" 'BEGIN { exit !(angle > 0.5) }'; then
    echo "The reloaded behaviour started from angle ${angle}, not the angle it had" >&2
    exit 1
fi
echo "Reloaded ConsumerGameplay: the second build runs, at angle ${angle}"
